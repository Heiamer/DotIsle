#![windows_subsystem = "windows"]
// The settings defaults are one large json! literal; the default macro recursion
// budget is not enough for it once the 1.3 keys are included.
#![recursion_limit = "256"]
mod activation;
mod bottom_osd;
mod top_popup;
mod cover_color;
mod cover_loader;
mod displays;
mod frame_pacing;
mod taskbar;
mod frame_stat;
mod material_preview;
mod motion_preview;

mod startup_preview;
mod surface;
mod update_activity;
#[cfg(test)]
mod update_exit_tests;
mod window_level;
use std::os::windows::process::CommandExt;
pub const DISPLAY_VERSION: &str = env!("CARGO_PKG_VERSION");
mod activities;
#[cfg(test)]
mod activity_delete_tests;
mod app_icon;
mod app_rules;
mod banner;
mod capsule_alert;
mod device_data_preview;
mod resident;
mod gesture_practice;
use gesture_practice::Step as PracticeStep;
mod resident_preview;
mod verification_code;
mod mail_otp;
mod dpapi;
mod volume;
mod screen_time;
mod reminder_plugins;
mod ai_quota;
mod agent_island;
mod agent_desktop;
mod compact;
mod config;
#[cfg(test)]
mod settings_pipe_fixture;
mod devices;
mod diagnostics;
mod foreground;
mod glow_preview;
mod history;
mod immersive_preview;
mod island_glow;
mod module_canvas;
mod module_updates;
mod layout;
mod lyric_marquee_preview;
mod lyric_presentation;
mod square_corners_preview;
mod liquid_preview;
mod liquid_timer;
mod m3e_preview;
mod motion;
mod morph_transition;
mod notifications;
mod osd;
mod popup_acrylic;
mod progress;
mod quick_reminder;
mod island_work;
mod renderer;
mod sound;
mod theme_accent;
mod timers;
mod todos;
mod vello_surface;

mod overview_widgets;
mod widget_data;
mod widget_metrics;
mod widget_system;
use base64::Engine;
use layout::{Layout, Rect};
use lyric_backend::{io, ipc::Server, runtime::Backend, shell};
use motion::{Frame, Options, Transition};
use renderer::{Renderer, Scene};
use serde_json::{json, Value};
use std::{
    cell::RefCell,
    ffi::{c_char, CStr},
    path::{Path, PathBuf},
    sync::{mpsc, Arc, Mutex, OnceLock},
    time::{Duration, Instant},
};
use windows::{
    core::{w, Result, PCWSTR},
    Win32::{
        Foundation::*,
        Graphics::Gdi::*,
        System::{
            Com::*,
            LibraryLoader::GetModuleHandleW,
            Diagnostics::ToolHelp::*,
            RemoteDesktop::{
                ProcessIdToSessionId, WTSRegisterSessionNotification,
                WTSUnRegisterSessionNotification, NOTIFY_FOR_THIS_SESSION,
            },
            Threading::*,
            WindowsProgramming::QueryUnbiasedInterruptTime,
        },
        UI::{HiDpi::*, Input::KeyboardAndMouse::*, Shell::*, WindowsAndMessaging::*},
    },
};
const WM_TRAY: u32 = WM_APP + 1;
const WM_SETTINGS: u32 = WM_APP + 2;
const WM_APPLY_WINDOW_LEVEL: u32 = WM_APP + 4;
const WM_REPOSITION_DISPLAY: u32 = WM_APP + 5;
static TASKBAR_CREATED_MSG: OnceLock<u32> = OnceLock::new();
fn taskbar_created_msg() -> u32 {
    *TASKBAR_CREATED_MSG.get_or_init(|| unsafe { RegisterWindowMessageW(w!("TaskbarCreated")) })
}
/// Synthetic AUMID for reminder banners, so a click opens the todo page instead
/// of trying to activate an external application.
const TODO_APP_ID: &str = "LyricIsland.Todo";
type Pending = (Value, mpsc::Sender<Value>);
/// One queued banner. Reminder banners are tracked by todo id so a completion or
/// deletion can cancel a banner that has not been presented yet.
struct Queued {
    pub notice: notifications::Notice,
    pub todo: Option<String>,
    pub chime: bool,
}
/// A parsed reminder awaiting an explicit commit. The token, not the original
/// text, is what commit accepts, so "明天"/"N分钟后" is never reinterpreted.
struct QuickPreview {
    pub token: String,
    pub title: String,
    pub date: String,
    pub time: String,
    pub expires: Instant,
}
/// Focus timers parked by the current lock. Kept after restart only as ordinary
/// paused state; nothing resumes automatically without a matching generation.
struct FocusResume {
    pub generation: u64,
    pub ids: Vec<String>,
    pub prompted: bool,
}
fn hotkey_code(name: &str) -> Option<(HOT_KEY_MODIFIERS, u32)> {
    // One parser for the recorder and the registration, so a binding the settings window accepts
    // is never one this side quietly drops.
    let hotkey = lyric_core::hotkey::Hotkey::parse(name)?;
    let mut mods = HOT_KEY_MODIFIERS(0);
    if hotkey.ctrl {
        mods |= MOD_CONTROL
    }
    if hotkey.alt {
        mods |= MOD_ALT
    }
    if hotkey.shift {
        mods |= MOD_SHIFT
    }
    if hotkey.win {
        mods |= MOD_WIN
    }
    Some((mods, hotkey.vk))
}
fn awake_ms() -> u64 {
    let mut value = 0u64;
    unsafe {
        let _ = QueryUnbiasedInterruptTime(&mut value);
    }
    (value / 10_000) as u64
}
static REQUESTS: OnceLock<Mutex<Vec<Pending>>> = OnceLock::new();
static WINDOW: OnceLock<isize> = OnceLock::new();
/// Floating placement must keep the whole host (card + shadows + dock) inside the
/// work area on short or edge-pinned displays. The old formula could place the dock
/// below the work area on a short monitor.
fn floating_host_y(work_top: i32, work_bottom: i32, top_fraction: f64, host_h: i32, scale: f64) -> i32 {
    let available = (work_bottom - work_top).max(1) as f64;
    let desired = work_top as f64 + (available - 40. * scale) * top_fraction - 24. * scale;
    let min = work_top as f64;
    let max = (work_bottom as f64 - host_h as f64).max(min);
    desired.round().clamp(min, max) as i32
}
fn inside_round_rect(r: Rect, radius: f64, x: f64, y: f64) -> bool {
    if ![r.x, r.y, r.w, r.h, radius, x, y]
        .iter()
        .all(|v| v.is_finite())
        || !r.contains(x, y)
    {
        return false;
    }
    let radius = radius.min(r.w / 2.).min(r.h / 2.).max(0.);
    // Work in local coordinates. At half-height, separately rounded absolute
    // clamp endpoints can reverse by one ULP during a morph and panic in f64::clamp.
    let dx = (((x - r.x) - r.w / 2.).abs() - (r.w / 2. - radius).max(0.)).max(0.);
    let dy = (((y - r.y) - r.h / 2.).abs() - (r.h / 2. - radius).max(0.)).max(0.);
    dx * dx + dy * dy <= radius * radius
}
/// "Appear when needed, retract once handled": decide whether the island must be
/// present from what is asking for attention right now. A feature merely being
/// switched on, or merely being selectable, is not a reason to stay on screen.
fn island_needed(
    valid: bool,
    playing: bool,
    hide_when_paused: bool,
    running_timer: bool,
    banner: bool,
    queue: bool,
    held: bool,
    manual: bool,
) -> bool {
    valid && (playing || !hide_when_paused) || running_timer || banner || queue || held || manual
}
unsafe extern "C" fn settings_callback(request: *const c_char) -> *mut c_char {
    let response = std::panic::catch_unwind(|| {
        let request = serde_json::from_slice::<Value>(CStr::from_ptr(request).to_bytes())
            .unwrap_or(Value::Null);
        let (tx, rx) = mpsc::channel();
        REQUESTS
            .get_or_init(Default::default)
            .lock()
            .unwrap()
            .push((request, tx));
        if let Some(h) = WINDOW.get() {
            let _ = PostMessageW(Some(HWND(*h as _)), WM_SETTINGS, WPARAM(0), LPARAM(0));
        }
        rx.recv_timeout(Duration::from_secs(5))
            .unwrap_or_else(|_| json!({"success":false,"message":"主窗口未响应"}))
    })
    .unwrap_or_else(|_| json!({"success":false,"message":"设置请求失败"}));
    let bytes = response.to_string();
    let p = CoTaskMemAlloc(bytes.len() + 1) as *mut u8;
    if !p.is_null() {
        std::ptr::copy_nonoverlapping(bytes.as_ptr(), p, bytes.len());
        *p.add(bytes.len()) = 0;
    }
    p as _
}
struct App {
    banner: banner::Banner,
    osd_banner: banner::Banner,
    alerts: capsule_alert::Hub,
    device_watch: capsule_alert::DeviceWatch,
    weather_watch: capsule_alert::WeatherWatch,
    screen_time: screen_time::Tracker,
    reminder_plugins: reminder_plugins::Scheduler,
    ai_quota: Option<Box<ai_quota::Monitor>>,
    agent: Option<Box<agent_island::Monitor>>,
    agent_previous: Option<String>,
    agent_focus_return: HWND,
    agent_auto_open: bool,
    agent_pressed_token: Option<u64>,
    plugins: dotisle_domain::plugins::Registry,
    last_context_poll: Instant,
    osd: osd::Hub,
    pending_osd: u32,
    notification_preview: bool,
    banner_todo: Option<String>,
    notification_listener: Option<notifications::Listener>,
    notification_state: Value,
    notification_icons: app_icon::Cache,
    hwnd: HWND,
    visual_hwnd: HWND,
    input_region: Option<[i32; 10]>,
    dragging: Option<(POINT, RECT)>,
    /// 按下后等待越过 6px 阈值；窗口本身始终不动。
    float_drag_arm: Option<(POINT, POINT, RECT)>,
    /// 已越过阈值，进入原地液体拖拽（画面按 elastic_drag 形变，窗口矩形不变）。
    liquid_dragging: bool,
    /// ColorOS 17 原地液体拖拽：偏移与各向异性缩放只作用于画面，绝不移动窗口。
    drag_offset_x: lyric_core::shared_motion::Spring,
    drag_offset_y: lyric_core::shared_motion::Spring,
    drag_scale_x: lyric_core::shared_motion::Spring,
    drag_scale_y: lyric_core::shared_motion::Spring,
    /// 拖拽弹簧仍在运动时为 true，让主循环保持 60fps 连续动画。
    drag_moving: bool,
    edge_hover_since: Option<Instant>,
    edge_revealed: bool,
    edge_leave_since: Option<Instant>,
    last_taskbar_probe: Option<taskbar::TaskbarProbe>,
    last_island_visibility_check: Instant,
    last_wellness_guard_check: Instant,
    taskbar_suppressed: bool,
    fullscreen_suppressed: bool,
    foreground_fullscreen: bool,
    taskbar_light: bool,
    todo_scroll: f64,
    todo_scroll_target: f64,
    todo_work: island_work::TodoSurfaceState,
    music_queue: Option<island_work::MusicQueue>,
    music_console_lyrics: bool,
    /// 当前占用播放器的应用图标（由媒体会话 `sourceId`/AUMID 异步解析），
    /// 展开卡右上角音源角标优先显示它，取不到时回退到红底音符。
    music_source_icon: Option<vello::peniko::ImageData>,
    music_source_icon_for: String,
    music_queue_default: island_work::MusicQueue,
    music_queue_at: Instant,
    press_binding: island_work::PressBinding,
    renderer: Option<Renderer>,
    base: PathBuf,
    data: PathBuf,
    settings: Value,
    wechat_warning: Option<(String, Instant)>,
    backend: Option<Arc<Backend>>,
    _server: Option<Server>,
    snapshot: Value,
    cover_loader: cover_loader::CoverLoader,
    pending_cover: Option<Option<renderer::PreparedCover>>,
    cover_preview: Option<PathBuf>,
    cover_version: u64,
    demo: bool,
    #[cfg(test)]
    persist_demo_settings: bool,
    layout: Layout,
    frame: Frame,
    transition: Option<Transition>,
    transition_start: Instant,
    sampled_ms: f64,
    music_controls: lyric_core::shared_motion::Spring,
    play_shape: lyric_core::shared_motion::Spring,
    feedback: [lyric_core::shared_motion::Spring; 64],
    feedback_moving: bool,
    last_dynamic_system: Option<u32>,
    expanded: bool,
    held: bool,
    suppress_hover_expand: bool,
    hover_since: Instant,
    tooltip_visible: bool,
    volume: volume::Volume,
    hover: i32,
    pressed: i32,
    seeking: bool,
    volume_dragging: bool,
    seek_fraction: f64,
    seek_track: String,
    seek_confirm: bool,
    command_busy: Arc<std::sync::atomic::AtomicBool>,
    start: Instant,
    last_poll: Instant,
    last_visible: Instant,
    lyric: String,
    previous_lyric: String,
    compact_secondary: String,
    compact_translation_motion: lyric_presentation::TranslationMotion,
    card_translation_motion: lyric_presentation::TranslationMotion,
    lyric_start: Instant,
    lyric_fill: lyric_presentation::Fill,
    compact_size: compact::Resize,
    compact_key: String,
    last_compact: Instant,
    todos: todos::Store,
    todo_now: todos::Now,
    last_schedule: Instant,
    history: history::Store,
    last_history_prune: Instant,
    queue: std::collections::VecDeque<Queued>,
    pending_page: Option<String>,
    pending_request: u64,
    pending_center_action: Value,
    practice: Option<gesture_practice::Practice>,
    updates: update_activity::Hub,
    update_return: String,
    update_until: Option<Instant>,
    update_card_deleted: bool,
    devices: devices::Hub,
    timers: timers::Store,
    selected: String,
    components: Vec<String>,
    panel: Option<activities::Panel>,
    previous_panel: Option<activities::Panel>,
    drag_panel: Option<activities::Panel>,
    drag_target: String,
    slide_outgoing: bool,
    switching: bool,
    slide: activities::Spring,
    slide_direction: f64,
    swipe: Option<activities::Swipe>,
    press_origin: Option<(f64, f64)>,
    /// The module that owned the pointer-down surface. A release can only
    /// activate the same module: a control that appears under the pointer after
    /// a module switch must never inherit a click that began on the old card.
    press_module: String,
    last_timer: Instant,
    last_tick: Instant,
    timer_fraction: u128,
    last_checkpoint: Instant,
    cursor_inside: bool,
    cursor_pos: Option<(f64, f64)>,
    leave_at: Option<Instant>,
    last_left: bool,
    user_hidden: bool,
    hidden_mini: bool,
    island_morph: morph_transition::IslandMorph,
    // A verification code surfaced while the island was manually hidden; the
    // hidden state returns once its alert is gone.
    restore_hidden: bool,
    display_wanted: bool,
    missing_since: Option<Instant>,
    manual_until: Option<Instant>,
    opacity: f64,
    fade_from: f64,
    fade_to: f64,
    fade_start: Instant,
    hide_at: Option<Instant>,
    dirty: bool,
    /// When the steady playback loop last drew. See `frame_pacing::CONTINUOUS_FPS`.
    continuous_last: Instant,
    glow: island_glow::State,
    module_updates:module_updates::Manager,
    shared_widget_data: widget_data::Hub,
    widgets: Option<Box<widget_system::Runtime>>,
    legacy_weather_city: Option<String>,
    widget_metrics: widget_metrics::Hub,
    resident: resident::Rotation,
    last_widget_host: Instant,
    greeting_pending: bool,
    center_process: Option<std::process::Child>,
    /// 请求显示控制中心后的兜底检查：(截止时间, 是否已经杀进程重启过一次)。
    center_verify: Option<(Instant, bool)>,

    settings_wake: Option<io::SettingsWake>,
    renderer_generation: u64,
    render_frames: u64,
    error: Option<String>,
    transparent: bool,
    activity: motion::Activity,
    cover_start: Instant,
    track_start: Instant,
    progress: progress::PlaybackProgress,
    outgoing_opacity: f64,
    outgoing_y: f64,
    quick: Vec<QuickPreview>,
    quick_commits: Vec<(String, String)>,
    pending_action: Option<String>,
    templates: timers::Templates,
    rules: app_rules::Store,
    foreground: foreground::Watcher,
    usage_date: String,
    last_awake: u64,
    last_rules_checkpoint: Instant,
    lock_generation: u64,
    session_locked: bool,
    focus_resume: Option<FocusResume>,
    /// One in-flight silent-control enable run; the result message is picked up by tick().
    bottom_osd: bottom_osd::Overlay,
    top_popup: top_popup::Overlay,
    music_mix: f64,
    music_start: Option<Instant>,
    music_custom: lyric_core::custom_layout::Layout,
    custom_from: Option<lyric_core::music_layout::MusicGeometry>,
    custom_start: Instant,
    /// Last app notification that was queued, so a store that reports the same
    /// message twice cannot make the banner open, close and open again.
    last_notice: Option<(String, f64)>,
    /// When the collapsed lyric last changed. Width retargets wait for it to settle.
    compact_stability: compact::Stability,
    acrylic_preview: Value,
}
impl App {
    fn new(base: PathBuf, data: PathBuf, demo: bool) -> Self {
        lyric_backend::updates::set_runtime_version(DISPLAY_VERSION);
        // Demo builds paint a synthetic track, but a font probe must still resolve the real
        // settings.json + preferences.json so the island honours fontScope exactly as shipping does.
        let settings = if demo && std::env::var_os("LYRICISLAND_FONT_PROBE").is_none() {
            config::defaults()
        } else {
            config::load(&data.join("settings.json"))
        };
        let options =
            serde_json::from_value::<Options>(settings["Motion"].clone()).unwrap_or_default();
        let backend = if demo {
            None
        } else {
            Some(Backend::new(
                settings.clone(),
                data.clone(),
                PathBuf::from(std::env::var_os("LOCALAPPDATA").unwrap_or_default()),
                data.join("Logs"),
            ))
        };
        let module_updates=module_updates::Manager::new(&base,&data,demo);
        let now = Instant::now();
        let snapshot = if demo {
            json!({"track":{"id":"demo","title":"晚风电台","artist":"DotIsle","sourceApp":"演示","durationSeconds":236.},"isPlaying":true,"positionSeconds":83.,"canSeek":true,"frame":{"currentLine":"景色は移ろい瞬く間に変わる","currentTranslation":"景色转瞬即逝","nextLine":"変わらないものはない","wordScanProgress":0.4}})
        } else {
            Value::Null
        };
        let notification_listener = if demo {
            None
        } else {
            Some(notifications::Listener::new(
                notifications::Policy::from_settings(&settings),
            ))
        };
        // Demo runs must never touch the user's real todo file.
        let todos = todos::Store::new(if demo {
            PathBuf::new()
        } else {
            data.join("todos.json")
        });
        let todo_now = todos::Now::local();
        let timers = timers::Store::new(if demo {
            PathBuf::new()
        } else {
            data.join("timers.json")
        });
        let shared_widget_data = widget_data::Hub::new(if demo {
            PathBuf::new()
        } else {
            data.join("focus-stats.json")
        });
        let widgets = (settings["WidgetSystemEnabled"] != false)
            .then(|| Box::new(widget_system::Runtime::new(&data, demo)));
        let legacy_weather_city = if widgets.is_none() && !demo {
            widget_system::saved_weather_city(&data)
        } else {
            None
        };
        let templates = timers::Templates::new(if demo {
            PathBuf::new()
        } else {
            data.join("workflows.json")
        });
        let foreground = foreground::Watcher::new();
        let mut rules = app_rules::Store::new(
            if demo {
                PathBuf::new()
            } else {
                data.join("rules.json")
            },
            if demo {
                PathBuf::new()
            } else {
                data.join("usage.json")
            },
            &todo_now.date,
        );
        rules.baseline_now(foreground.path.as_deref(), foreground.segment);
        let usage_date = todo_now.date.clone();
        let plugins=dotisle_domain::plugins::Registry::new(data.join("plugins.json"));
        let screen_time = screen_time::Tracker::new(if demo {PathBuf::new()}else{data.join("screen-time.json")},awake_ms());
        let reminder_plugins = reminder_plugins::Scheduler::new(&settings["ReminderPlugins"]);
        let mut history = history::Store::new(if demo {
            PathBuf::new()
        } else {
            data.join("history.json")
        });
        let history_days = || {
            settings["NotificationHistoryDays"]
                .as_u64()
                .unwrap_or(7)
                .clamp(1, 30) as u32
        };
        let epoch = || {
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap_or_default()
                .as_secs() as i64
        };
        history.prune(history_days(), epoch());
        let compact_size =
            compact::Resize::new(settings["CompactWidth"].as_f64().unwrap_or(260.), 40.);
        let music_custom =
            lyric_core::custom_layout::Layout::from_value(&settings["MusicCustomLayout"])
                .unwrap_or_default();
        let music_mix = layout::MusicLayout::from_setting(
            settings["MusicExpandedLayout"].as_str().unwrap_or(""),
        )
        .position();
        let layout = Layout::new(settings["CompactWidth"].as_f64().unwrap_or(260.));
        let updates = update_activity::Hub::new(&data);
        Self {
            bottom_osd: bottom_osd::Overlay::new(),
            top_popup: top_popup::Overlay::new(),
            updates,
            update_return: "music".into(),
            update_until: None,
            update_card_deleted: false,
            banner: banner::Banner::default(),
            osd_banner: banner::Banner::default(),
            osd: osd::Hub::default(),
            pending_osd: 0,
            notification_preview: false,
            banner_todo: None,
            notification_listener,
            notification_state: json!({"access":"disabled","message":"通知提醒已关闭","apps":[]}),
            notification_icons: Default::default(),
            hwnd: HWND::default(),
            visual_hwnd: HWND::default(),
            input_region: None,
            dragging: None,
            float_drag_arm: None,
            drag_offset_x: lyric_core::shared_motion::Spring::new(0.),
            drag_offset_y: lyric_core::shared_motion::Spring::new(0.),
            drag_scale_x: lyric_core::shared_motion::Spring::new(1.),
            drag_scale_y: lyric_core::shared_motion::Spring::new(1.),
            liquid_dragging: false,
            drag_moving: false,
            edge_hover_since: None,
            edge_revealed: false,
            edge_leave_since: None,
            last_taskbar_probe: None,
            last_island_visibility_check: now - Duration::from_secs(1),
            last_wellness_guard_check: now - Duration::from_secs(1),
            taskbar_suppressed: false,
            fullscreen_suppressed: false,
            foreground_fullscreen: false,
            taskbar_light: taskbar::is_system_light_taskbar(),
            todo_scroll: 0.,
            todo_scroll_target: 0.,
            todo_work: Default::default(),
            music_queue: None,
            music_console_lyrics: false,
            music_source_icon: None,
            music_source_icon_for: String::new(),
            music_queue_default: Default::default(),
            music_queue_at: now,
            press_binding: Default::default(),
            renderer: None,
            base,
            data,
            layout,
            settings,
            wechat_warning: None,
            backend,
            _server: None,
            snapshot,
            cover_loader: Default::default(),
            pending_cover: None,
            cover_preview: None,
            cover_version: 0,
            demo,
            #[cfg(test)]
            persist_demo_settings: false,
            frame: Frame::hidden(options),
            transition: None,
            transition_start: now,
            sampled_ms: 0.,
            music_controls: lyric_core::shared_motion::Spring::new(0.),
            play_shape: lyric_core::shared_motion::Spring::new(0.),
            feedback: [lyric_core::shared_motion::Spring::new(0.); 64],
            feedback_moving: false,
            last_dynamic_system: None,
            expanded: false,
            held: false,
            suppress_hover_expand: false,
            hover_since: now,
            tooltip_visible: false,
            volume: volume::Volume::default(),
            hover: -1,
            pressed: 0,
            seeking: false,
            volume_dragging: false,
            seek_fraction: 0.,
            seek_track: String::new(),
            seek_confirm: false,
            command_busy: Arc::new(std::sync::atomic::AtomicBool::new(false)),
            start: now,
            last_poll: now - Duration::from_secs(1),
            last_visible: now,
            lyric: "打开播放器，开始一首音乐".into(),
            previous_lyric: String::new(),
            compact_secondary: String::new(),
            compact_translation_motion: Default::default(),
            card_translation_motion: Default::default(),
            lyric_start: now - Duration::from_secs(2),
            lyric_fill: Default::default(),
            compact_size,
            compact_key: String::new(),
            last_compact: now,
            todos,
            todo_now,
            last_schedule: now,
            history,
            last_history_prune: now,
            queue: std::collections::VecDeque::new(),
            pending_page: None,
            pending_request: 0,
            pending_center_action: Value::Null,
            practice: None,
            devices: devices::Hub::default(),
            timers,
            selected: "music".into(),
            components: vec!["music".into()],
            panel: None,
            previous_panel: None,
            drag_panel: None,
            drag_target: String::new(),
            slide_outgoing: false,
            switching: false,
            slide: activities::Spring::default(),
            slide_direction: 1.,
            swipe: None,
            press_origin: None,
            press_module: String::new(),
            last_timer: now,
            last_tick: now,
            timer_fraction: 0,
            last_checkpoint: now,
            cursor_inside: false,
            cursor_pos: None,
            leave_at: None,
            last_left: false,
            user_hidden: false,
            hidden_mini: false,
            island_morph: morph_transition::IslandMorph::new(),
            restore_hidden: false,
            display_wanted: demo,
            missing_since: None,
            manual_until: None,
            opacity: if demo { 1. } else { 0. },
            fade_from: 0.,
            fade_to: if demo { 1. } else { 0. },
            fade_start: now,
            hide_at: None,
            dirty: true,
            continuous_last: now - Duration::from_secs(1),
            glow: Default::default(),
            module_updates,
            shared_widget_data,
            widgets,
            legacy_weather_city,
            widget_metrics: Default::default(),
            resident: Default::default(),
            last_widget_host: now - Duration::from_secs(6),
            greeting_pending: false,
            alerts: Default::default(),
            device_watch: Default::default(),
            weather_watch: Default::default(),
            screen_time,
            reminder_plugins,
            ai_quota: None,
            agent: None,
            agent_previous: None,
            agent_focus_return: HWND::default(),
            agent_auto_open: false,
            agent_pressed_token: None,
            plugins,
            last_context_poll: now-Duration::from_secs(2),
            center_process: None,
            center_verify: None,

            settings_wake: io::SettingsWake::new(),
            renderer_generation: 0,
            render_frames: 0,
            error: None,
            transparent: false,
            activity: motion::Activity::new(),
            cover_start: now - Duration::from_secs(1),
            track_start: now - Duration::from_secs(1),
            progress: progress::PlaybackProgress::default(),
            outgoing_opacity: 1.,
            outgoing_y: 0.,
            music_mix,
            music_start: None,
            music_custom,
            custom_from: None,
            custom_start: now,
            last_notice: None,
            acrylic_preview: json!({}),
            compact_stability: compact::Stability::default(),
            quick: vec![],
            quick_commits: vec![],
            pending_action: None,
            templates,
            rules,
            foreground,
            usage_date,
            last_awake: awake_ms(),
            last_rules_checkpoint: now,
            lock_generation: 0,
            session_locked: false,
            focus_resume: None,
        }
    }
    fn glow_target(&self) -> island_glow::Kind {
        use island_glow::Kind;
        if self.mini() || self.opacity <= 0.001 {
            return Kind::Off;
        }
        if self.flag("UpdateGlowEnabled", false)
            && matches!(
                self.updates.phase(),
                "checking" | "downloading" | "verifying" | "applying" | "restarting"
            )
        {
            return Kind::Update;
        }
        if self.flag("TimerGlowEnabled", false)
            && self.panel.as_ref().is_some_and(|p| {
                p.kind == 1 && p.running && p.timer.as_ref().is_some_and(|t| !t.indefinite)
            })
        {
            return Kind::Timer;
        }
        if self.flag("MusicGlowEnabled", false)
            && self.selected == "music"
            && self.snapshot["isPlaying"] == true
        {
            return if self.settings["MusicGlowMode"] == "Rhythm" {
                Kind::MusicRhythm
            } else {
                Kind::MusicBreath
            };
        }
        Kind::Off
    }
    fn liquid_timer_visible(&self) -> bool {
        self.opacity > 0.001
            && !self.expanded
            && self.flag("Animation", true)
            && self.panel.as_ref().is_some_and(|p| {
                p.kind == 1 && p.running && p.timer.as_ref().is_some_and(|timer| !timer.indefinite)
            })
    }
    fn taskbar_mode(&self) -> bool {
        self.flag("TaskbarModeEnabled", false) && self.practice.is_none()
    }
    fn island_suppressed(&self) -> bool {
        self.taskbar_suppressed || self.fullscreen_suppressed
    }
    fn taskbar_always_show(&self) -> bool {
        self.taskbar_mode() && self.flag("TaskbarAlwaysShow", true)
    }
    fn taskbar_width(&self) -> f64 {
        self.settings["TaskbarWidth"]
            .as_f64()
            .unwrap_or(340.)
            .clamp(220., 640.)
    }
    fn effective_topmost(&self) -> bool {
        self.flag("AlwaysOnTop", true) || self.taskbar_mode()
    }
    fn refresh_components(&mut self) {
        if self.practice.is_some() {
            self.practice_components();
            return;
        }
        if (self.flag("IslandKeepVisibleEnabled", false) || self.taskbar_always_show())
            && !self.demo && self.snapshot["isPlaying"] != true && !self.active_tasks()
            && !(self.updates.selectable() && !self.update_card_deleted)
        {
            if self.selected != resident::ID {
                self.selected = resident::ID.into();
                self.components.clear();
                self.components.push(resident::ID.into());
                self.panel = Some(activities::Panel { kind: resident::KIND, ..Default::default() });
                self.compact_key.clear();
                self.dirty = true;
            }
            if !self.user_hidden || self.restore_hidden {
                self.update_resident();
            } else {
                self.resident.suspend();
            }
            return;
        }
        let leaving_resident = self.selected == resident::ID && !self.expanded;
        if self.selected != "music" { self.music_queue = None; }
        if self.selected != "todos" { self.todo_work.clear_transient(); }
        if leaving_resident { self.resident.suspend(); }
        let mut components = vec![];
        if self.updates.selectable() && !self.update_card_deleted {
            components.push("update".into());
        }
        if self.demo || self.snapshot["track"].is_object() {
            components.push("music".to_string());
        }
        if self.flag("TodoIslandEnabled", true)
            && self.todos.items.iter().any(|t| !t.done(&self.todo_now))
        {
            components.push("todos".into());
        }
        for t in &self.timers.items {
            components.push(format!("timer:{}", t.id));
        }
        if self.agent_visible() { components.push(agent_island::ID.into()); }
        if let Some(order) = self.settings["IslandModuleOrder"].as_array() {
            // Critical updates keep their reserved priority. The navigation order
            // of active modules follows the control center preferences.
            components.sort_by_key(|id| {
                let module = if id == "music" { "music" }
                    else if id.starts_with("timer:") { "focus" }
                    else if id == agent_island::ID { "quota" }
                    else { return if id == "update" { 0 } else { order.len() + 1 }; };
                order.iter().position(|value| value == module).map_or(order.len() + 1, |i| i + 1)
            });
        }
        components.extend(self.plugins.island_ids());
        if components.is_empty() {
            components.push("music".into());
        }
        // Keep the expanded resident panel selected across snapshot refreshes.
        if self.selected == resident::ID
            && self.expanded
            && !components.iter().any(|component| component == resident::ID)
        {
            components.push(resident::ID.into());
        }
        if !components.contains(&self.selected) {
            let running = self.timers.items.iter().find(|t| t.running && !t.finished);
            self.selected = if leaving_resident && components[0] != "update" && self.snapshot["isPlaying"] != true {
                running.map_or_else(|| components[0].clone(), |t| format!("timer:{}", t.id))
            } else {
                components[0].clone()
            };
        }
        // 原版多卡切换依赖稳定的组件顺序：滑动按列表顺序前后轮换，
        // 选中模块不再被提前到首位，否则同一方向连续滑动会在两张卡之间往返。
        self.components = components;
        self.panel = if self.selected == resident::ID {
            Some(activities::Panel { kind: resident::KIND, ..Default::default() })
        } else {
            self.component_panel(&self.selected)
        };
    }
    fn update_resident(&mut self) {
        let expanded = self.expanded || self.frame.card_reveal > 0.01;
        let paused = expanded || self.cursor_inside || self.banner.visible()
            || self.osd_banner.visible() || self.bottom_osd.visible()
            || self.alerts.visible() || self.alerts.pending() || !self.queue.is_empty();
        let choices = resident::Choices {
            time: self.flag(resident::TIME, true),
            system: self.flag(resident::SYSTEM, false),
            devices: self.flag(resident::DEVICES, false),
        };
        if self.resident.update(Instant::now(), choices, &self.widget_metrics.value, paused, expanded, || {
            let local = unsafe { windows::Win32::System::SystemInformation::GetLocalTime() };
            (local.wHour, local.wMinute)
        }) {
            self.dirty = true;
        }
    }
    fn agent_view(&self) -> &agent_island::View {
        static EMPTY: std::sync::LazyLock<agent_island::View> = std::sync::LazyLock::new(agent_island::View::default);
        self.agent.as_ref().map_or(&*EMPTY, |agent| &agent.view)
    }
    fn agent_view_mut(&mut self) -> &mut agent_island::View {
        &mut self.agent.as_mut().expect("agent card is active").view
    }
    fn agent_visible(&self) -> bool { !self.agent_view().tiles.is_empty() || self.agent_view().prompt.is_some() }
    fn component_panel(&self, id: &str) -> Option<activities::Panel> {
        if id == agent_island::ID {
            return Some(activities::Panel { kind: agent_island::KIND, ..Default::default() });
        }
        if self.practice.is_some() { return gesture_practice::panel(id); }
        if id == "update" {
            Some(self.updates.panel())
        } else if id == "todos" {
            let tasks = self
                .todos
                .items
                .iter()
                .filter(|t| !t.done(&self.todo_now))
                .take(120)
                .map(|t| activities::Task {
                    id: t.id.clone(),
                    title: t.title.clone(),
                    detail: format!(
                        "{} {}{}",
                        t.date,
                        t.time,
                        if t.daily { " · 每天" } else { "" }
                    ),
                    color: 0xff000000
                        | u32::from_str_radix(t.color.trim_start_matches('#'), 16)
                            .unwrap_or(0xf3d79b),
                    snooze: island_work::todo_can_snooze(t, &self.todo_now),
                })
                .collect();
            let total_items = self.todos.items.len();
            let completed = self.todos.items.iter().filter(|t| t.done(&self.todo_now)).count();
            Some(activities::Panel {
                kind: 2,
                title: "待办清单".into(),
                value: format!(
                    "{} 项待办",
                    self.todos
                        .items
                        .iter()
                        .filter(|t| !t.done(&self.todo_now))
                        .count()
                ),
                subtitle: "记住重要的小事".into(),
                accent: 0xfff3d79b,
                tasks,
                completed,
                total_items,
                ..Default::default()
            })
        } else if let Some(id) = id.strip_prefix("plugin:") {
            let p=self.plugins.get(id)?;let blocks:Vec<dotisle_domain::plugins::ResolvedBlock>=serde_json::from_value(p["views"]["island"].clone()).ok()?;
            let value=blocks.iter().find(|b|b.kind=="metric"||b.kind=="text").map(|b|b.text.clone()).unwrap_or_default();
            Some(activities::Panel{
                kind:4,
                title:p["name"].as_str().unwrap_or(id).into(),
                value,
                subtitle:p["description"].as_str().unwrap_or("").into(),
                badge:"API v1".into(),
                blocks,
                ..Default::default()
            })
        } else if let Some(id) = id.strip_prefix("timer:") {
            self.timers
                .items
                .iter()
                .find(|t| t.id == id)
                .map(|t| t.panel())
        } else {
            None
        }
    }
    fn select_component(&mut self, id: &str, direction: i32) {
        if !self.components.iter().any(|c| c == id) || self.selected == id {
            return;
        }
        if self.selected==agent_island::ID {
            self.agent_auto_open=false;
            if self.agent_view().editing {unsafe{self.end_agent_edit(false,true);}}
        }
        self.hide_at = None;
        self.manual_until = Some(Instant::now() + Duration::from_secs(6));
        self.slide_outgoing = true;
        self.previous_panel = self.panel.clone();
        self.selected = id.into();
        self.refresh_components();
        self.compact_key.clear();
        self.slide_direction = if direction < 0 { -1. } else { 1. };
        self.switching = self.flag("Animation", true);
        self.slide.set(if self.switching {
            self.slide_direction
                * if self.expanded {
                    self.layout.card.w
                } else {
                    self.layout.capsule.w
                }
        } else {
            0.
        });
        self.dirty = true;
    }
    fn cycle_component(&mut self, direction: i32) {
        self.refresh_components();
        let n = self.components.len();
        if n < 2 {
            return;
        }
        let i = self
            .components
            .iter()
            .position(|c| c == &self.selected)
            .unwrap_or(0);
        let next = (i as i32 + direction).rem_euclid(n as i32) as usize;
        let id = self.components[next].clone();
        self.select_component(&id, direction);
    }
    fn hidden_display(&self) -> &str {
        self.settings["HiddenDisplay"].as_str().unwrap_or("Strip")
    }
    fn practice_preview(&self) -> bool {
        self.practice.is_none() || self.practice_step() == Some(PracticeStep::Recover)
    }
    fn hidden_mini_mode(&self) -> bool {
        self.hidden_mini
            && self.user_hidden
            && !self.edge_revealed
            && !self.taskbar_mode()
            && self.practice_preview()
    }
    fn hidden_edge(&self) -> bool {
        self.user_hidden
            && !self.edge_revealed
            && !self.hidden_mini
            && !self.taskbar_mode()
            && self.practice_preview()
            && self.hidden_display() == "Strip"
    }
    fn hidden_edge_rect(&self) -> Rect {
        let c = self.layout.capsule;
        let width = 56.0_f64.min(c.w.max(1.));
        // 蓝条紧贴屏幕最顶缘（work.top + 1 DIP），由 HARDWARE_TOP_INSET=3 的宿主坐标映射反推局部 y
        let top_y = (c.y - self.island_top_gap() + 1.0).max(0.);
        Rect::new(c.x + (c.w - width) / 2., top_y, width, 5.)
    }
    /// 蓝条视觉保持 56×5，点击热区贴顶扩展至 14dp 高、水平各扩 6dp，避免过细难触发。
    fn hidden_edge_hit_rect(&self) -> Rect {
        let bar = self.hidden_edge_rect();
        let x = (bar.x - 6.).max(0.);
        let y = (bar.y - 2.).max(0.);
        let w = (bar.w + 12.).min((self.layout.host.w - x).max(1.));
        let h = 14.0_f64.min((self.layout.host.h - y).max(1.));
        Rect::new(x, y, w, h)
    }
    fn capsule_corner_radius(&self, h: f64) -> f64 {
        if self.layout.is_taskbar() {
            8.0
        } else {
            // One rule for the collapsed shell everywhere: automatic (null),
            // a legacy stored 0/NaN or an explicit value capped to h/2.
            lyric_core::island_layout::capsule_shell_radius(
                self.settings["CapsuleCornerRadius"].as_f64(),
                h,
            )
        }
    }
    /// 捕获当前壳体实时视觉几何与混合权重，用于无缝启动或中途打断四向形变。
    fn live_morph_origin(&self, now: f64) -> (Rect, f64, f64, f64, f64) {
        if self.island_morph.active() {
            let p = self.island_morph.presentation(now, self.layout.host);
            return (p.rect, p.radius, p.strip_mix, p.mini_mix, p.card_mix);
        }
        if self.hidden_edge() {
            return (self.hidden_edge_rect(), 2.5, 1., 0., 0.);
        }
        let (rect, rad) = self.shape();
        let mini_mix = if self.mini() { 1. } else { 0. };
        let card_mix = if self.expanded || self.frame.card_reveal > 0.01 {
            self.frame.card_reveal.max(if self.expanded { 1. } else { 0. })
        } else {
            0.
        };
        (rect, rad, 0., mini_mix, card_mix)
    }
    fn enter_hidden_edge(&mut self) {
        let now0 = self.start.elapsed().as_secs_f64();
        let (mut from_rect, mut from_radius, from_strip, from_mini, from_card) =
            self.live_morph_origin(now0);
        if from_rect.w < 10. || from_rect.h < 4. {
            from_rect = self.layout.capsule;
            from_radius = self.capsule_corner_radius(from_rect.h);
        }
        let was_visible = !self.taskbar_mode()
            && (self.opacity > 0.01 || self.display_wanted || self.island_morph.active());
        let collapse_ms = self.options().collapse_duration;

        // 若从展开态直接隐藏，复位卡片展开状态并沿用当前大轮廓直接缩成蓝条/Mini
        if self.expanded || self.frame.card_reveal > 0.001 {
            self.expanded = false;
            self.held = false;
            self.transition = None;
            self.frame = Frame::hidden(self.options());
        }

        self.user_hidden = true;
        self.restore_hidden = false;
        self.edge_revealed = false;
        self.edge_hover_since = None;
        self.edge_leave_since = None;
        self.hide_at = None;
        self.missing_since = None;
        self.suppress_hover_expand = false;
        let display = self.hidden_display().to_owned();
        self.hidden_mini = display == "Mini";
        if display == "None" {
            self.island_morph.cancel();
            self.display_wanted = false;
            self.fade(0.);
        } else {
            self.display_wanted = true;
            self.opacity = 1.;
            self.fade(1.);
        }
        self.dirty = true;
        unsafe {
            let _ = self.position();
            let now = self.start.elapsed().as_secs_f64();
            if display != "None" {
                let _ = window_level::apply(self.visual_hwnd, self.hwnd, true, false);
            }
            if display == "Strip" && !self.taskbar_mode() && self.hidden_edge() {
                let target_rect = self.hidden_edge_rect();
                self.island_morph.transition_with_card(
                    from_rect,
                    from_radius,
                    from_strip,
                    from_mini,
                    from_card,
                    morph_transition::IslandMode::Strip,
                    target_rect,
                    2.5,
                    now,
                    self.flag("Animation", true),
                    collapse_ms,
                );
            } else if display == "Mini" && was_visible && self.hidden_mini_mode() {
                self.poll();
                let (tw, th) = self
                    .measure_compact_layout()
                    .unwrap_or((self.compact_base(), 14.));
                self.compact_size = compact::Resize::new(tw, th);
                self.layout.set_compact(tw, th);
                let target_rect = self.layout.capsule;
                let target_rad = self.capsule_corner_radius(th);
                self.island_morph.transition_with_card(
                    from_rect,
                    from_radius,
                    from_strip,
                    from_mini,
                    from_card,
                    morph_transition::IslandMode::Mini,
                    target_rect,
                    target_rad,
                    now,
                    self.flag("Animation", true),
                    collapse_ms,
                );
            }
            let _ = self.sync_input_region();
        }
        self.diag("enter-hidden");
    }
    fn reveal_hidden_edge(&mut self) {
        let now0 = self.start.elapsed().as_secs_f64();
        let was_strip = self.hidden_edge()
            || (self.island_morph.active()
                && self.island_morph.mode() == morph_transition::IslandMode::Strip);
        let was_morphable = !self.taskbar_mode()
            && (self.hidden_edge() || self.hidden_mini_mode() || self.island_morph.active());
        let (from_rect, from_radius, from_strip, from_mini, from_card) =
            self.live_morph_origin(now0);
        let expand_ms = self.options().duration;

        // 还原回紧凑灵动岛：强制维持未展开状态并阻断悬停误展开
        self.expanded = false;
        self.held = false;
        self.transition = None;
        self.frame = Frame::hidden(self.options());
        self.suppress_hover_expand = true;
        self.leave_at = None;

        self.user_hidden = false;
        self.hidden_mini = false;
        self.edge_revealed = false;
        self.edge_leave_since = None;
        self.restore_hidden = false;
        self.display_wanted = true;
        self.opacity = 1.;
        self.manual_until = Some(Instant::now() + Duration::from_secs(6));
        self.fade(1.);
        self.dirty = true;
        if self.practice_step() == Some(PracticeStep::Recover) {
            self.practice_event(PracticeStep::Recover);
        }

        // 内容实时接力：先立即同步当前时间线歌词/译文/封面（未唱完保留该句，已唱完切至下一句）
        self.poll();
        if was_strip {
            self.previous_lyric.clear();
            self.compact_translation_motion = Default::default();
            self.lyric_start = Instant::now() - Duration::from_millis(300);
        }

        unsafe {
            let _ = self.position();
            let now = self.start.elapsed().as_secs_f64();
            let _ = window_level::apply(self.visual_hwnd, self.hwnd, self.effective_topmost(), false);
            if was_morphable {
                let default_h = compact::collapsed_height(self.mini());
                let (tw, th) = self
                    .measure_compact_layout()
                    .unwrap_or((self.compact_base(), default_h));
                self.compact_size = compact::Resize::new(tw, th);
                self.layout.set_compact(tw, th);
                let to_mode = if self.mini() {
                    morph_transition::IslandMode::Mini
                } else {
                    morph_transition::IslandMode::Normal
                };
                let target_rect = self.layout.capsule;
                let target_rad = self.capsule_corner_radius(th);
                self.island_morph.transition_with_card(
                    from_rect,
                    from_radius,
                    from_strip,
                    from_mini,
                    from_card,
                    to_mode,
                    target_rect,
                    target_rad,
                    now,
                    self.flag("Animation", true),
                    expand_ms,
                );
            }
            let _ = self.sync_input_region();
        }
    }
    /// 左键点击顶部隐藏蓝条：从 56×5 蓝条一气呵成直接连续形变为完整展开卡片，绝不先缩再弹两段跳变。
    fn reveal_hidden_edge_to_card(&mut self) {
        let now0 = self.start.elapsed().as_secs_f64();
        let (from_rect, from_radius, from_strip, from_mini, from_card) =
            self.live_morph_origin(now0);
        let expand_ms = self.options().duration;

        self.expanded = true;
        self.held = true;
        self.transition = None;
        self.frame = Frame::expanded();
        self.suppress_hover_expand = false;
        self.leave_at = None;

        self.user_hidden = false;
        self.hidden_mini = false;
        self.edge_revealed = false;
        self.edge_leave_since = None;
        self.restore_hidden = false;
        self.display_wanted = true;
        self.opacity = 1.;
        self.manual_until = Some(Instant::now() + Duration::from_secs(6));
        self.fade(1.);
        self.dirty = true;
        if self.practice_step() == Some(PracticeStep::Recover) {
            self.practice_event(PracticeStep::Recover);
        }

        self.poll();
        unsafe {
            let _ = self.position();
            let now = self.start.elapsed().as_secs_f64();
            let _ = window_level::apply(self.visual_hwnd, self.hwnd, self.effective_topmost(), false);
            if !self.taskbar_mode() {
                let target_rect = self.layout.card;
                let target_rad = self.options().radius;
                self.island_morph.transition_with_card(
                    from_rect,
                    from_radius,
                    from_strip,
                    from_mini,
                    from_card,
                    morph_transition::IslandMode::Card,
                    target_rect,
                    target_rad,
                    now,
                    self.flag("Animation", true),
                    expand_ms,
                );
            }
            let _ = self.sync_input_region();
        }
        self.diag("reveal-edge-card");
    }
    fn hide_by_gesture(&mut self) {
        self.practice_event(PracticeStep::Hide);
        self.held = false;
        self.leave_at = None;
        self.hide_at = None;
        self.seeking = false;
        self.pressed = 0;
        self.drag_target.clear();
        self.drag_panel = None;
        self.swipe = None;
        if self.practice.is_none() || self.practice_step() == Some(PracticeStep::Recover) {
            // 先保留隐藏前状态调用 enter_hidden_edge()，确保 live_morph_origin() 捕获到真实起点坐标
            self.enter_hidden_edge();
        } else {
            self.user_hidden = true;
            self.restore_hidden = false;
            self.edge_revealed = false;
            self.edge_hover_since = None;
            self.edge_leave_since = None;
            self.island_morph.cancel();
            self.fade(0.);
        }
        self.dirty = true;
    }
    /// 手动隐藏期间收到需要展示的通知或提醒时，临时唤出灵动岛并在弹窗结束后自动恢复隐藏。
    fn wake_for_transient_notice(&mut self) -> bool {
        if self.island_suppressed() { return false; }
        if !self.user_hidden {
            return true;
        }
        if self.practice.is_some()
            || self.session_locked
            || self.flag("PauseNotifications", false)
        {
            return false;
        }
        self.island_morph.cancel();
        self.restore_hidden = true;
        self.user_hidden = false;
        self.hidden_mini = false;
        self.edge_revealed = false;
        self.display_wanted = true;
        unsafe {
            let _ = self.position();
        }
        self.fade(1.);
        self.dirty = true;
        true
    }
    fn can_swipe(&self, hit: i32) -> bool {
        self.flag("SwipeActivities", true)
            && (self.practice.is_none() || self.practice_step() == Some(PracticeStep::Swipe))
            && !self.banner.visible()
            && !self.alerts.visible()
            && self.separated_satellite()
            && (matches!(hit, 0 | 1 | 13 | 40..=42) || (hit >= 1000 && hit < 1100))
    }
    fn finish_swipe(&mut self, swipe: activities::Swipe) -> bool {
        if !swipe.active {
            return false;
        }
        // A flick is a decision even when the finger only travelled twenty pixels. Without
        // this a quick throw springs back to where it started, which is the first gesture
        // everyone tries and the one that reads as broken.
        // 原版多卡切换：展开卡片恢复左右滑动/轻扫轮换模块，单卡显示 + 横向切换。
        let direction = {
            let flick = swipe.flick();
            if flick != 0 {
                flick
            } else {
                swipe.direction()
            }
        };
        let width = if self.expanded {
            self.layout.card.w
        } else {
            self.layout.capsule.w
        };
        let offset = motion::rubber(swipe.dx, width);
        if direction != 0 {
            let before = self.selected.clone();
            self.cycle_component(direction);
            if self.selected != before { self.practice_event(PracticeStep::Swipe); }
            if self.flag("Animation", true) {
                self.slide
                    .release(self.slide_direction * width + offset, swipe.velocity);
            }
        } else {
            self.slide.release(
                if self.flag("Animation", true) {
                    offset
                } else {
                    0.
                },
                swipe.velocity,
            );
            self.slide_outgoing = false;
            self.switching = self.flag("Animation", true);
        }
        self.drag_target.clear();
        self.drag_panel = None;
        self.pressed = 0;
        self.dirty = true;
        true
    }
    fn active_timer_action(&mut self, action: &str) {
        let Some(id) = self.selected.strip_prefix("timer:").map(str::to_owned) else {
            return;
        };
        let Some(t) = self.timers.items.iter().find(|t| t.id == id) else {
            return;
        };
        let revision = t.revision;
        let action = if action == "toggle" {
            t.primary_action()
        } else {
            action
        };
        self.advance_timers(Instant::now());
        if let Err(e) = self.timers.act(&id, action, Some(revision)) {
            self.error = Some(e);
        }
        self.refresh_components();
        self.dirty = true;
    }
    unsafe fn show_timer_mode(&mut self, stopwatch: bool) {
        let found = self.timers.items.iter().rev()
            .find(|timer| (timer.mode == "stopwatch") == stopwatch && self.selected == format!("timer:{}", timer.id))
            .or_else(|| self.timers.items.iter().rev().find(|timer| (timer.mode == "stopwatch") == stopwatch));
        if let Some(timer) = found {
            let id = format!("timer:{}", timer.id);
            self.select_component(&id, 1);
        } else {
            let mode = if stopwatch { "stopwatch" } else { "countdown" };
            let reply = self.request(json!({"version":1,"command":"timerCreate","value":{"mode":mode,"duration":1500,"startPaused":true}}));
            if reply["success"] != true {
                self.error = reply["message"].as_str().map(str::to_owned);
            }
        }
    }
    fn flag(&self, k: &str, default: bool) -> bool {
        self.settings[k].as_bool().unwrap_or(default)
    }
    /// Prefer the single-file launcher when one extracted this copy: a versioned runtime folder
    /// changes on every update, so registering it would break login startup after the next release.
    fn startup_target(&self) -> PathBuf {
        if self.base.join("Installed.json").exists() || self.base.join("Portable.json").is_file() {
            return self.base.join("LyricIsland.exe");
        }
        if let Ok(text) = std::fs::read_to_string(self.base.join("launcher.txt")) {
            let path = PathBuf::from(text.trim());
            if path.is_file() {
                return path;
            }
        }
        std::env::current_exe().unwrap_or_else(|_| self.base.join("LyricIsland.exe"))
    }
    fn apply_startup(&mut self) -> std::result::Result<(), String> {
        shell::set_startup(
            self.flag("AutoStart", true),
            &self.startup_target().to_string_lossy(),
            &self.data.join("settings.json"),
            &self.settings,
            None,
        )
    }
    fn island_top_gap(&self) -> f64 {
        self.settings["IslandTopGap"].as_f64().unwrap_or(lyric_core::island_layout::HARDWARE_TOP_INSET).clamp(0., 24.)
    }
    fn separated_satellite(&self) -> bool { self.flag("IslandDualSatellite", true) && self.components.len() > 1 }
    fn mini(&self) -> bool {
        self.hidden_mini || self.settings["IslandSizeMode"].as_str() == Some("Mini")
    }
    fn music_geometry(&self) -> lyric_core::music_layout::MusicGeometry {
        let w = self.layout.card.w;
        let layout = layout::MusicLayout::from_setting(
            self.settings["MusicExpandedLayout"].as_str().unwrap_or(""),
        );
        let scale = unsafe { GetDpiForWindow(self.hwnd).max(96) as f64 / 96. };
        let font = self.settings["FontSize"].as_f64().unwrap_or(12.5);
        let target = if self.music_custom.enabled {
            self.music_custom.geometry(w, scale, font, self.music_mix)
        } else {
            lyric_core::music_layout::expanded_music_geometry(w, layout, self.music_mix, scale, font, self.music_console_lyrics)
        };
        if let Some(from) = self.custom_from {
            let t = lyric_core::music_layout::music_layout_mix(
                0.,
                1.,
                self.custom_start.elapsed().as_secs_f64(),
            );
            lyric_core::music_layout::MusicGeometry::between(&from, &target, t)
        } else {
            target
        }
    }
    /// The A1 obsidian composition. Hit testing gates A1-only targets with the
    /// same material/layout rule its painter uses, so hidden controls never win a
    /// click merely because classic materials still need their old targets.
    fn a1_music(&self) -> bool {
        !self.music_custom.enabled
            && self.music_mix <= 2.35
            && matches!(
                self.settings["IslandMaterial"].as_str().unwrap_or("SmokedCrystal"),
                "SmokedCrystal" | "LightField" | "AcrylicClassic"
            )
            && !self.flag("DynamicColorHighContrast", false)
    }
    fn card_to_music_x(&self, screen_x: f64) -> Option<f64> {
        if !self.expanded {
            return None;
        }
        let (shape, _) = self.shape();
        let scale = (shape.w / self.layout.card.w).min(shape.h / self.layout.card.h);
        if !(scale > 0.) {
            return None;
        }
        let tx = shape.x + (shape.w - self.layout.card.w * scale) * 0.5;
        Some((screen_x - tx) / scale)
    }
    fn volume_fraction_at(&self, screen_x: f64) -> Option<f64> {
        let lx = self.card_to_music_x(screen_x)?;
        let rail = self.music_geometry().volume_rail;
        (rail.w > 0.).then(|| ((lx - rail.x) / rail.w).clamp(0., 1.))
    }
    fn set_volume_fraction(&mut self, fraction: f64) {
        let fraction = fraction.clamp(0., 1.);
        if self.demo {
            // Safe QA fixture: never touch the system endpoint. Production still
            // writes the real default device and only reports its real level.
            self.volume.level = Some((fraction * 100.).round() as u8);
            self.volume.muted = false;
        } else if let Err(error) = self.volume.set_fraction(fraction) {
            self.error = Some(error.to_string());
        }
        self.dirty = true;
    }
    /// Start a bounded rail drag at a screen-local DIP x. Returns false when the
    /// A1 rail is not present, so a click can fall through to normal activation.
    fn begin_volume_drag(&mut self, screen_x: f64) -> bool {
        if self.volume.level.is_none() {
            return false;
        }
        let Some(fraction) = self.volume_fraction_at(screen_x) else { return false };
        self.volume_dragging = true;
        self.set_volume_fraction(fraction);
        true
    }
    fn update_volume_drag(&mut self, screen_x: f64) {
        if self.volume_dragging {
            if let Some(fraction) = self.volume_fraction_at(screen_x) {
                self.set_volume_fraction(fraction);
            }
        }
    }
    fn finish_volume_drag(&mut self) -> bool {
        std::mem::take(&mut self.volume_dragging)
    }
    /// Open the queue layer over the music card. The card itself is untouched: this
    /// only swaps which surface the shell paints, and the music card keeps
    /// every one of its own geometry values.
    fn music_queue_open(&mut self) {
        self.music_queue_at = Instant::now();
        self.music_queue = Some(island_work::MusicQueue {
            status: island_work::MusicQueueStatus::Unavailable,
            source_id: self.snapshot["sourceId"].as_str().unwrap_or("").into(),
            track_id: self.snapshot["track"]["id"].as_str().unwrap_or("").into(),
            ..Default::default()
        });
        self.pressed = 0;
        self.press_binding = Default::default();
        self.seeking = false;
        self.volume_dragging = false;
        self.swipe = None;
        self.dirty = true;
    }
    fn music_queue_back(&mut self) {
        if self.music_queue.is_some() {
            self.music_queue = None;
            self.music_queue_at = Instant::now();
            self.pressed = 0;
            self.press_binding = Default::default();
            self.press_origin = None;
            self.press_module.clear();
            self.dirty = true;
        }
    }
    fn todo_work_hit(&self, x: f64, y: f64) -> i32 {
        self.todo_work_hit_in(self.layout.card.w, self.layout.card.h, self.panel.as_ref(), x, y)
    }
    fn todo_work_hit_in(
        &self,
        w: f64,
        h: f64,
        panel: Option<&activities::Panel>,
        x: f64,
        y: f64,
    ) -> i32 {
        if layout::a1_close(w).contains(x, y) { return layout::ACTIVITY_CLOSE; }
        match &self.todo_work.surface {
            island_work::TodoSurface::Create => {
                if layout::a1_todo_paste(w, h).contains(x, y) { return island_work::TODO_PASTE; }
                if layout::a1_todo_edit(w, h).contains(x, y) { return island_work::TODO_EDIT; }
                if layout::a1_todo_back(w, h).contains(x, y) { return island_work::TODO_BACK; }
                if layout::a1_todo_create(w, h).contains(x, y) && self.todo_work.preview.as_ref().is_some_and(|p| p.draft.is_some() && !p.busy) { return island_work::TODO_CREATE; }
                return 0;
            }
            island_work::TodoSurface::Snooze { id, original_index } => {
                if layout::a1_todo_back(w, h).contains(x, y) { return island_work::TODO_BACK; }
                for (action, rect) in layout::a1_todo_snooze_options(w, h) {
                    if rect.contains(x, y) && self.todos.items.iter().any(|todo| todo.id == *id && island_work::todo_can_snooze(todo, &self.todo_now)) { return action; }
                }
                let _ = original_index;
                return 0;
            }
            island_work::TodoSurface::List => {}
        }
        if layout::a1_todo_new(w).contains(x, y) { return 80; }
        if layout::a1_todo_footer(w, h).contains(x, y) { return 7; }
        if self.todo_work.mutation.as_ref().is_some_and(|m| m.error.is_some()) && layout::a1_todo_retry(w, h).contains(x, y) { return island_work::TODO_RETRY; }
        if self.todo_work.mutation.as_ref().is_some_and(|m| m.may_undo(&self.todos.items, Instant::now())) && layout::a1_todo_undo(w, h).contains(x, y) { return island_work::TODO_UNDO; }
        let count = panel.map(|p| p.tasks.len()).unwrap_or(0);
        if let Some(i) = layout::a1_todo_hit(w, h, count, self.todo_scroll, x, y) {
            if let Some(task) = panel.and_then(|p| p.tasks.get(i)) {
                if let Some(todo) = self.todos.items.iter().find(|todo| todo.id == task.id) {
                    if island_work::todo_can_snooze(todo, &self.todo_now)
                        && layout::a1_todo_time_hit(w, i, self.todo_scroll).contains(x, y)
                    { return island_work::TODO_SNOOZE_BASE + i as i32; }
                }
                if layout::a1_todo_complete_hit(w, i, self.todo_scroll, task.snooze).contains(x, y)
                    && self.todo_work.mutation.as_ref().is_none_or(|m| m.id != task.id || m.error.is_some())
                { return 1000 + i as i32; }
            }
        }
        0
    }
    fn todo_open_create(&mut self) {
        self.todo_work.clear_transient();
        self.todo_work.surface = island_work::TodoSurface::Create;
        self.dirty = true;
    }
    fn todo_paste_preview(&mut self) {
        if self.todo_work.preview.as_ref().is_some_and(|p| p.busy) { return; }
        let result = island_work::read_clipboard(self.hwnd).and_then(|raw| {
            self.todo_now = todos::Now::local();
            quick_reminder::parse(&raw, &self.todo_now)
                .map(|draft| (raw, Some(draft)))
                .map_err(|error| error.message)
        });
        let (request, token) = self.todo_work.next_identity();
        self.todo_work.preview = Some(match result {
            Ok((raw, draft)) => island_work::TodoPreview { raw, draft, message: None, busy: false, request: Some(request), token: Some(token) },
            Err(message) => island_work::TodoPreview { raw: String::new(), draft: None, message: Some(message), busy: false, request: None, token: None },
        });
        self.dirty = true;
    }
    fn todo_create_preview(&mut self) {
        let Some(preview) = self.todo_work.preview.as_ref() else { return; };
        if preview.busy { return; }
        let Some(draft) = preview.draft.clone() else { return; };
        let raw = preview.raw.clone();
        let Some(request) = preview.request.clone() else { return; };
        let Some(token) = preview.token.clone() else { return; };
        self.todo_now = todos::Now::local();
        if format!("{} {}", draft.date, draft.time) <= format!("{} {}", self.todo_now.date, self.todo_now.time) {
            self.todo_work.preview.as_mut().unwrap().message = Some("提醒时间已到，请重新预览".into()); return;
        }
        let parsed = self.quick_preview_inner(&raw, Some(&token));
        if parsed["success"] != true {
            if let Some(preview) = self.todo_work.preview.as_mut() { preview.message = parsed["message"].as_str().map(str::to_owned); }
            return;
        }
        if let Some(preview) = self.todo_work.preview.as_mut() { preview.busy = true; }
        let result = self.quick_commit(&token, &request);
        if result["success"] == true {
            let id = result["id"].as_str().unwrap_or("").to_owned();
            self.todo_work.clear_transient();
            self.todo_work.feedback = Some(("已创建提醒".into(), Instant::now() + island_work::UNDO_LIFETIME));
            if let Some(index) = self.todos.items.iter().filter(|todo| !todo.done(&self.todo_now)).position(|todo| todo.id == id) {
                self.todo_scroll_target = (index as f64 * layout::A1_TODO_ROW_STEP - 10.).max(0.);
            }
            self.refresh_components();
        } else if let Some(preview) = self.todo_work.preview.as_mut() {
            preview.busy = false;
            preview.message = Some(result["message"].as_str().unwrap_or("保存失败，请重试").into());
        }
        self.dirty = true;
    }
    fn todo_complete(&mut self, id: &str) {
        let Some(before) = self.todos.items.iter().find(|todo| todo.id == id && !todo.done(&self.todo_now)).cloned() else {
            self.todo_work.feedback = Some(("待办已更新，请重新选择".into(), Instant::now() + island_work::UNDO_LIFETIME)); return;
        };
        self.todo_now = todos::Now::local();
        match self.todos.complete(id, true, &self.todo_now) {
            Ok(()) => {
                let Some(expected) = self.todos.items.iter().find(|todo| todo.id == id).cloned() else { self.todo_work.feedback = Some(("完成结果已变化，请在管理页核对".into(), Instant::now() + island_work::UNDO_LIFETIME)); return; };
                self.cancel_todo(id);
                self.todo_work.mutation = Some(island_work::TodoMutation { id: id.into(), before: before.clone(), expected, original_index: self.todos.items.iter().position(|todo| todo.id == id).unwrap_or(usize::MAX), action: island_work::TodoAction::Complete, undo: Some(Instant::now() + island_work::UNDO_LIFETIME), error: None });
                self.todo_work.feedback = Some((format!("已勾掉「{}」", before.title), Instant::now() + island_work::UNDO_LIFETIME));
                self.refresh_components();
            }
            Err(error) => self.todo_work.feedback = Some((format!("完成失败：{error}"), Instant::now() + Duration::from_secs(8))),
        }
        self.dirty = true;
    }
    fn todo_snooze(&mut self, choice: i32) {
        let island_work::TodoSurface::Snooze { id, original_index } = self.todo_work.surface.clone() else { return; };
        let Some(before) = self.todos.items.iter().find(|todo| todo.id == id && !todo.done(&self.todo_now)).cloned() else {
            self.todo_work.feedback = Some(("待办已更新，请重新选择".into(), Instant::now() + island_work::UNDO_LIFETIME)); return;
        };
        if !island_work::todo_can_snooze(&before, &self.todo_now) {
            self.todo_work.feedback = Some(("无未来提醒或重复任务请使用管理页".into(), Instant::now() + island_work::UNDO_LIFETIME)); return;
        }
        self.todo_now = todos::Now::local();
        let result = match choice {
            1110 => self.todos.snooze(&id, 10, &self.todo_now),
            1111 => self.todos.snooze(&id, 60, &self.todo_now),
            1112 => { let date = todos::add_minutes(&self.todo_now.date, "00:00", 1440); self.todos.snooze_until(&id, &date[..10], "09:00", &self.todo_now) }
            _ => return,
        };
        match result {
            Ok(()) => if let Some(expected) = self.todos.items.iter().find(|todo| todo.id == id).cloned() {
                self.todo_work.mutation = Some(island_work::TodoMutation { id: id.clone(), before, expected, original_index, action: island_work::TodoAction::Snooze, undo: Some(Instant::now() + island_work::UNDO_LIFETIME), error: None });
                self.todo_work.feedback = Some(("已延后".into(), Instant::now() + island_work::UNDO_LIFETIME));
                self.todo_work.surface = island_work::TodoSurface::List;
                // `original_index` is a full-list index; scrolling needs the visible row instead.
                if let Some(index) = self.todos.items.iter().filter(|todo| !todo.done(&self.todo_now)).position(|todo| todo.id == id) {
                    self.todo_scroll_target = (index as f64 * layout::A1_TODO_ROW_STEP - 10.).max(0.);
                }
                self.refresh_components();
            },
            Err(error) => self.todo_work.feedback = Some((format!("延后失败：{error}"), Instant::now() + Duration::from_secs(8))),
        }
        self.dirty = true;
    }
    fn todo_undo(&mut self) {
        let Some(mutation) = self.todo_work.mutation.clone() else { return; };
        if !mutation.may_undo(&self.todos.items, Instant::now()) {
            self.todo_work.feedback = Some(("撤销已过期或任务已变化，请在管理页核对".into(), Instant::now() + Duration::from_secs(8)));
            return;
        }
        match self.todos.restore_snapshot(&mutation.before, &mutation.expected, mutation.original_index) {
            Ok(()) => {
                self.cancel_todo(&mutation.id);
                self.todo_work.mutation = None;
                self.todo_work.feedback = Some(("已恢复原待办与提醒".into(), Instant::now() + Duration::from_secs(3)));
                if let Some(index) = self.todos.items.iter().filter(|todo| !todo.done(&self.todo_now)).position(|todo| todo.id == mutation.id) { self.todo_scroll_target = (index as f64 * layout::A1_TODO_ROW_STEP - 10.).max(0.); }
                self.refresh_components();
            }
            Err(error) => {
                if let Some(mutation) = self.todo_work.mutation.as_mut() { mutation.undo = None; mutation.error = Some(error); }
            }
        }
        self.dirty = true;
    }
    fn music_queue_hit(&self, x: f64, y: f64) -> i32 {
        if !self.card_actions_ready()
            || self.music_queue_at.elapsed() < Duration::from_millis(220)
            || self.hidden_edge() || self.island_suppressed()
            || self.banner.visible() || self.osd_banner.visible() || self.alerts.visible()
        { return 0; }
        let g = island_work::music_queue_geometry();
        if g.back.contains(x, y) { return island_work::MUSIC_QUEUE_BACK; }
        // The primary action needs a source to open; without one it stays a dead slot.
        if g.open.contains(x, y) && self.music_queue.as_ref().is_some_and(|q| !q.source_id.is_empty()) {
            return island_work::MUSIC_QUEUE_OPEN;
        }
        0
    }
    /// 所有标准展开卡（含 Acrylic 与 LightField 烟熏水晶模式）共享 ColorOS 17 Tier M / Tier L 统一几何。
    fn a1_panel_shell(&self) -> bool {
        if self.practice.is_some() { return false; }
        if self.flag("DynamicColorHighContrast", false) { return false; }
        self.selected == resident::ID
            || self.panel.as_ref().is_some_and(|p| (1..=4).contains(&p.kind))
    }
    fn card_width(&self) -> f64 { lyric_core::island_layout::CARD_WIDTH }
    /// 按 ColorOS 17 三档尺寸铁律自动返回当前展开卡高度：
    /// - 倒计时 / 秒表活动卡：Tier M `92 DIP`
    /// - 音乐、番茄专注、待办清单、常驻、更新、插件、AI 额度：Tier L `168 DIP`
    fn card_height(&self) -> f64 {
        // 所有展开卡（计时、秒表、音乐、待办、更新、常驻、插件、AI 额度）统一
        // 使用 Tier L 标准展开卡尺寸 404 × 168，不再区分 92 高的活动卡。
        lyric_core::island_layout::CARD_HEIGHT
    }
    fn music_target(&self) -> f64 {
        layout::MusicLayout::from_setting(
            self.settings["MusicExpandedLayout"].as_str().unwrap_or(""),
        )
        .position()
    }
    fn start_music_shift(&mut self) {
        let target = self.music_target();
        if (self.music_mix - target).abs() >= 0.001 {
            self.music_mix = target;
            self.music_start = (self.expanded && self.flag("Animation", true)).then(Instant::now);
        }
        self.dirty = true;
    }
    fn shape(&self) -> (Rect, f64) {
        let closed_r = if self.layout.is_taskbar() {
            6.0
        } else {
            lyric_core::island_layout::capsule_shell_radius(
                self.settings["CapsuleCornerRadius"].as_f64(),
                self.layout.capsule.h,
            )
        };
        self.layout.morph_shape_with_radii(
            self.frame.card_reveal,
            closed_r,
            self.options().radius,
        )
    }
    fn options(&self) -> Options {
        let mut options: Options =
            serde_json::from_value(self.settings["Motion"].clone()).unwrap_or_default();
        // The expanded card's Motion.Radius shares the defect: a stored 0/NaN
        // from the legacy slider squared the card and every morph frame.
        options.radius = crate::motion::sanitize_radius(options.radius);
        options
    }
    fn rebuild_layout(&mut self) {
        let taskbar_mode = self.taskbar_mode();
        let tb_w = self.taskbar_width();
        let base = if taskbar_mode { tb_w } else { self.compact_base() };
        self.layout = Layout::new(base);
        let card_w = self.card_width();
        self.layout.card.w = card_w;
        self.layout.card.h = self.card_height();
        // 下方预留 112 DIP 透明画布，容纳原地液体拖拽的拉伸与尾部光雾。
        self.layout.host.h = self.layout.host.h.max(
            self.layout.card.y
                + self.layout.card.h
                + lyric_core::island_layout::DRAG_BOTTOM_MARGIN,
        );
        if taskbar_mode {
            if (self.compact_size.width_target - tb_w).abs() > 1. || (self.compact_size.height_target - 38.).abs() > 1. {
                self.compact_size = compact::Resize::new(tb_w, 38.);
            }
        } else if (self.compact_size.height_target < 30.) != self.mini() || (self.compact_size.height_target - 38.).abs() < 0.5 && !self.mini() {
            self.compact_size = compact::Resize::new(base, compact::collapsed_height(self.mini()));
        }
        self.layout
            .set_compact(self.compact_size.width, self.compact_size.height);
        // Keep both HWNDs and the swapchain large enough for the complete opening,
        // the satellite, and the fixed-width notification. The contour animates
        // within this common coordinate space.
        self.layout.reserve_compact(
            tb_w.max(
                self.settings["AutoCompactMaxWidth"]
                    .as_f64()
                    .unwrap_or(420.)
                    .max(base),
            ).max(agent_island::MAX_COMPACT_WIDTH) + 64.,
        );
        self.layout.card.x = (self.layout.host.w - card_w) / 2.;
        self.compact_key = String::new();
    }
    fn target_monitor(&self) -> HMONITOR {
        displays::resolve_monitor(self.settings["Display"].as_str().unwrap_or(""))
    }
    unsafe fn position(&mut self) -> Result<()> {
        self.position_on(self.target_monitor())
    }
    unsafe fn position_hosts(&self, x: i32, y: i32, width: i32, height: i32, flags: SET_WINDOW_POS_FLAGS) -> Result<()> {
        let batch = BeginDeferWindowPos(2)?;
        let batch = DeferWindowPos(batch, self.visual_hwnd, None, x, y, width, height, flags)?;
        let batch = DeferWindowPos(batch, self.hwnd, None, x, y, width, height, flags)?;
        EndDeferWindowPos(batch)
    }
    unsafe fn position_on(&mut self, monitor: HMONITOR) -> Result<()> {
        self.rebuild_layout();
        // Headless demo fixtures exercise the same layout/request path without a Win32 host.
        #[cfg(test)]
        if self.demo && self.hwnd == HWND::default() && self.visual_hwnd == HWND::default() {
            return Ok(());
        }
        let mut info = MONITORINFO {
            cbSize: std::mem::size_of::<MONITORINFO>() as u32,
            ..Default::default()
        };
        GetMonitorInfoW(monitor, &mut info).ok()?;
        // Compute geometry at the destination DPI even before the HWND moves.
        let dpi = lyric_backend::displays::monitor_dpi(monitor)
            .unwrap_or_else(|| GetDpiForWindow(self.hwnd).max(96)) as f64;
        let scale = dpi / 96.;
        let work = info.rcWork;
        let taskbar_mode = self.taskbar_mode();
        self.taskbar_light = taskbar::is_system_light_taskbar();
        let (x, y, width, height) = if taskbar_mode {
            if let Some(probe) = taskbar::probe_for_monitor(monitor) {
                self.last_taskbar_probe = Some(probe);
                let align = self.settings["TaskbarDockAlign"].as_str().unwrap_or("Free");
                let pos_pct = self.settings["TaskbarPosition"].as_f64().unwrap_or(18.);
                let dock = taskbar::compute_dock_placement(
                    probe,
                    align,
                    pos_pct,
                    self.layout.host.w,
                    self.layout.capsule.w,
                    self.layout.card.w,
                    scale,
                );
                let top = taskbar::top_dock(probe.taskbar, info.rcMonitor);
                let anchor = if top { layout::Anchor::TaskbarTop } else { layout::Anchor::TaskbarBottom };
                self.layout.configure_anchor(anchor, dock.taskbar_height_dp);
                self.layout.align_dock(dock.capsule_center_in_host_dp, dock.card_center_in_host_dp);
                let w_px = (self.layout.host.w * scale).ceil() as i32;
                let h_px = (self.layout.host.h * scale).ceil() as i32;
                let y = if top {
                    (probe.taskbar.top + probe.taskbar.bottom) / 2 - ((self.layout.capsule.y + self.layout.capsule.h / 2.) * scale).round() as i32
                } else { dock.win_bottom - h_px };
                (dock.win_x, y, w_px, h_px)
            } else {
                self.last_taskbar_probe = None;
                self.layout.configure_anchor(layout::Anchor::TaskbarBottom, 48.);
                let w_px = (self.layout.host.w * scale).ceil() as i32;
                let h_px = (self.layout.host.h * scale).ceil() as i32;
                let m = info.rcMonitor;
                let mx = (m.left + (m.right - m.left - w_px) / 2).clamp(m.left, (m.right - w_px).max(m.left));
                (mx, m.bottom - h_px, w_px, h_px)
            }
        } else {
            self.last_taskbar_probe = None;
            self.layout.configure_anchor(layout::Anchor::Island, 48.);
            let width = (self.layout.host.w * scale).ceil() as i32;
            let height = (self.layout.host.h * scale).ceil() as i32;
            let floating = self.flag("Floating", false);
            let center = if floating {
                self.settings["CenterX"].as_f64().unwrap_or(0.5)
            } else {
                0.5
            };
            let x = (work.left as f64 + (work.right - work.left) as f64 * center - width as f64 / 2.)
                .round() as i32;
            let x = x.clamp(work.left, (work.right - width).max(work.left));
            let y = if floating {
                floating_host_y(
                    work.top,
                    work.bottom,
                    self.settings["TopFraction"].as_f64().unwrap_or(0.015),
                    height,
                    scale,
                )
            } else {
                work.top + ((self.island_top_gap() - self.layout.card.y) * scale).round() as i32
            };
            (x, y, width, height)
        };
        self.position_hosts(x, y, width, height, SWP_NOACTIVATE | SWP_NOZORDER)?;
        let rebuild = !self.renderer.as_ref().is_some_and(|r| {
            r.width == width as u32
                && r.height == height as u32
                && (r.dpi - dpi as f32).abs() < 0.01
        });
        if rebuild {
            // An existing renderer only needs a resize; a missing one is created on
            // demand by the first visible frame (`ensure_renderer`), so a hidden
            // island never pays for a wgpu + Vello context it is not painting with.
            if let Some(renderer) = &mut self.renderer {
                renderer.resize(width as u32, height as u32, dpi as f32);
            }
        }
        window_level::apply(
            self.visual_hwnd,
            self.hwnd,
            self.effective_topmost(),
            false,
        )?;
        self.input_region = None;
        self.sync_input_region()?;
        self.dirty = true;
        if rebuild {
            self.draw()?;
        }
        Ok(())
    }
    fn delete_activity(&mut self) -> std::result::Result<(), String> {
        if self.selected == "music" || self.panel.is_none() || !self.expanded {
            return Ok(());
        }
        let selected = self.selected.clone();
        if let Some(id) = selected.strip_prefix("timer:") {
            let revision = self.timers.items.iter().find(|t|t.id==id).map(|t|t.revision);
            self.timers.act(id, "delete", revision)?;
        } else if let Some(id) = selected.strip_prefix("plugin:") {
            self.plugins.change(id, None)?;
        } else if selected == "todos" {
            let before = self.settings["TodoIslandEnabled"].clone();
            self.settings["TodoIslandEnabled"] = json!(false);
            if let Err(error) = self.save() {
                self.settings["TodoIslandEnabled"] = before;
                return Err(error);
            }
        } else if selected == "update" {
            // Delete the presentation without cancelling work owned by the updater.
            self.update_card_deleted = true;
            self.updates.reminder = false;
            self.update_until = None;
        } else {
            return Ok(());
        }
        self.held = false;
        self.manual_until = None;
        self.leave_at = None;
        self.suppress_hover_expand = true;
        self.cursor_inside = true;
        self.retarget(false);
        self.refresh_components();
        self.compact_key.clear();
        self.dirty = true;
        if let Some(wake) = &self.settings_wake { wake.signal(); }
        Ok(())
    }
    fn track_pointer_presence(&mut self, inside: bool) {
        // A closing or morphing surface can cross the pointer; wait for the morph to settle.
        if !inside && self.transition.is_none() && !self.island_morph.active() {
            self.suppress_hover_expand = false;
        }
        if !self.banner.visible() && inside && !self.cursor_inside {
            self.leave_at = None;
            let on_tb_ctrl = self.layout.is_taskbar() && !self.expanded && [3, 4, 5].contains(&self.hover);
            if !on_tb_ctrl
                && !self.user_hidden
                && !self.island_morph.active()
                && !self.suppress_hover_expand
                && !self.mini()
                && self.flag("HoverExpand", false)
                && (self.practice.is_none() || self.practice_step() == Some(PracticeStep::HoverExpand))
            {
                let was_expanded = self.expanded;
                self.retarget(true);
                if !was_expanded && self.expanded { self.practice_event(PracticeStep::HoverExpand); }
            }
        }
        if !inside && self.cursor_inside && !self.held {
            self.leave_at = Some(Instant::now());
        }
        if self.cursor_inside != inside && self.taskbar_mode() {
            self.dirty = true;
        }
        self.cursor_inside = inside;
    }
    fn retarget(&mut self, expanded: bool) {
        self.diag(if expanded { "retarget-open-before" } else { "retarget-close-before" });
        if expanded {
            // An explicit expansion supersedes any pending retract. If a fade-out
            // is still in flight, leaving fade_to at 0 would keep driving the whole
            // window transparent while the card is already opening.
            self.display_wanted = true;
            self.hide_at = None;
            self.missing_since = None;
            self.fade(1.);
        }
        if !expanded {
            self.agent_auto_open=false;
            if self.agent_view().editing { unsafe { self.end_agent_edit(false, true); } }
        }
        if self.expanded && !expanded {
            self.manual_until = None;
        }
        // Retire an idle manual expansion in the same gesture, while its content is alive.
        if !expanded
            && !self.base_needed()
            && !self.banner.visible()
            && !self.osd_banner.visible()
            && !self.alerts.visible()
            && !self.alerts.pending()
            && self.queue.is_empty()
        {
            self.display_wanted = false;
            // Never start the whole-window fade while the card is still collapsing.
            // The fade (170 ms) is much shorter than the collapse transition
            // (440 ms), so opacity would hit 0 around the middle of the morph and
            // draw() would hide the visual window while the card is still visible
            // in the frame state — the "island suddenly turns transparent" blink.
            // Defer it until the collapse has settled; tick() fires hide_at later.
            if self.expanded {
                let settle = if self.flag("Animation", true) {
                    self.options().collapse_duration as u64 + 40
                } else {
                    0
                };
                self.hide_at = Some(Instant::now() + Duration::from_millis(settle));
            } else if self.transition.is_none() && !self.island_morph.active() {
                self.hide_at = None;
                self.fade(0.);
            }
        }
        if self.expanded == expanded {
            return;
        }
        let velocity = self
            .transition
            .as_ref()
            .map(|t| t.velocity(self.sampled_ms))
            .unwrap_or_default();
        self.expanded = expanded;
        if !expanded
            && self.island_morph.active()
            && self.island_morph.mode() == morph_transition::IslandMode::Card
        {
            // The card morph belongs to an opening gesture; collapsing supersedes
            // it. Cancel before the close transition starts so paint, shape() and
            // the input region follow the frame instead of a stale morph.
            self.island_morph.cancel();
            self.input_region = None;
            self.diag("morph-cancel-on-collapse");
        }
        let o = self.options();
        if self.flag("Animation", true) {
            self.transition = Some(Transition::new(expanded, self.frame, o, velocity, false));
            self.transition_start = Instant::now();
            self.sampled_ms = 0.;
        } else {
            self.transition = None;
            self.frame = if expanded {
                Frame::expanded()
            } else {
                Frame::hidden(o)
            };
        }
        self.diag(if expanded { "retarget-open-after" } else { "retarget-close-after" });
        self.dirty = true;
    }
    /// Drag resistance stays continuous beyond the surface width.
    fn swipe_offset(&self) -> f64 {
        let Some(swipe) = self.swipe.filter(|s| s.active) else {
            return 0.;
        };
        let width = if self.expanded {
            self.layout.card.w
        } else {
            self.layout.capsule.w
        };
        motion::rubber(swipe.dx, width)
    }
    fn fade(&mut self, target: f64) {
        // A whole-window fade-out must never race an expand/collapse transition:
        // opacity reaching 0 mid-morph makes draw() hide the visual window and the
        // island blinks fully transparent. Expansion paths also call fade(1) so a
        // fade-in can always cancel an in-flight fade-out.
        if target <= 0.001 && (self.transition.is_some() || self.island_morph.active()) {
            return;
        }
        if self.fade_to != target {
            if target > self.fade_to {
                if let Err(e) = unsafe {
                    window_level::apply(
                        self.visual_hwnd,
                        self.hwnd,
                        self.effective_topmost(),
                        false,
                    )
                } {
                    self.error = Some(e.to_string());
                }
            }
            self.fade_from = self.opacity;
            self.fade_to = target;
            self.fade_start = Instant::now();
            self.dirty = true;
        }
    }
    fn command(&mut self, action: &str, seconds: f64) {
        if self.demo {
            if action == "seek" {
                self.snapshot["positionSeconds"] = json!(seconds);
                self.dirty = true;
            }
            return;
        }
        if let Some(backend) = &self.backend {
            if let Err(error) = backend.enqueue(action, seconds) {
                self.show_notice(
                    notifications::Notice {
                        app_id: "LyricIsland.System.Seek".into(),
                        app_name: "点屿".into(),
                        title: "播放操作未完成".into(),
                        body: error,
                        icon: None,
                        source_id: None,
                    },
                    true,
                    None,
                    false,
                );
            }
        }
    }
    fn show_settings(&mut self) {
        self.show_settings_page("")
    }
    /// Open the settings window, optionally asking it to land on a named page.
    ///
    /// A window that is already running cannot be re-launched, so the request is
    /// also published as `pendingPage` in the state reply; the settings window
    /// reads it on its next refresh and switches itself.
    /// The settings process is started only on demand: an always-resident warm
    /// copy kept a second full GPU context (wgpu adapter + Vello pipelines +
    /// fonts) alive for the whole session, which dominated the app's memory
    /// footprint even though the window was never opened.
    fn show_settings_page(&mut self, page: &str) {
        self.pending_request=self.pending_request.wrapping_add(1);
        self.pending_center_action=Value::Null;
        let page = if page.is_empty() {
            self.settings["ControlCenterStartPage"].as_str().unwrap_or("overview")
        } else {
            page
        };
        self.pending_page = Some(if page == "widgets" && self.widgets.is_none() {
            "overview"
        } else {
            page
        }.to_owned());
        // A running MyGo center picks up pendingPage from its next state refresh,
        // so waking it is enough. The center feeds the desktop widget host.
        if self
            .center_process
            .as_mut()
            .is_some_and(|p| p.try_wait().ok().flatten().is_none())
        {
            if let Some(wake) = io::SettingsWake::new() {
                wake.signal();
            }
            // A wake can be swallowed by a center that is already shutting down or
            // whose window is parked off-screen. Verify the window really appears;
            // otherwise verify_center_visibility() kills and relaunches it once.
            self.arm_center_verify(false);
            return;
        }
        // The user explicitly asked for the settings window, and no live child
        // was there to wake. Start a visible center; launching a warm one would
        // leave nothing on screen until the visibility fallback replaced it.
        self.launch_center(false);
        self.arm_center_verify(false);
    }
    fn arm_center_verify(&mut self, retried: bool) {
        self.center_verify = self
            .center_process
            .as_ref()
            .map(|_| (Instant::now() + Duration::from_millis(2000), retried));
    }
    /// The native side owns the last word on whether the settings request worked:
    /// a live child process is not enough, its window must be visible on a real
    /// monitor. A hidden center left by an earlier instance used to answer the
    /// wake event and keep the new instance from ever showing anything.
    fn verify_center_visibility(&mut self) {
        let Some((deadline, retried)) = self.center_verify else {
            return;
        };
        if Instant::now() < deadline {
            return;
        }
        let Some(pid) = self.center_process.as_mut().and_then(|p| {
            // A child that already exited is not a live center; drop the handle
            // and let the retry path decide whether to relaunch.
            match p.try_wait() {
                Ok(Some(_)) => None,
                _ => Some(p.id()),
            }
        }) else {
            self.center_verify = None;
            return;
        };
        if center_window_visible(pid) {
            self.center_verify = None;
            return;
        }
        if retried {
            self.center_verify = None;
            if self.error.is_none() {
                self.error = Some("控制中心未能显示，请重试".into());
            }
            return;
        }
        Self::terminate_child(&mut self.center_process);
        self.launch_center(false);
        self.arm_center_verify(true);
    }
    fn launch_center(&mut self, warm: bool) {
        let exe = self.base.join("LyricIsland.Center.exe");
        if !exe.is_file() {
            self.error = Some("设置组件缺失，请完整解压运行包".into());
            return;
        }
        let mut command = std::process::Command::new(exe);
        if warm { command.arg("--warm"); }
        // Open the GUI executable directly, detached from the caller's console.
        // A hidden/minimized startup show state would also affect the actual UI.
        self.center_process = command
            .creation_flags(windows::Win32::System::Threading::DETACHED_PROCESS.0)
            .stdin(std::process::Stdio::null())
            .stdout(std::process::Stdio::null())
            .stderr(std::process::Stdio::null())
            .env("LYRICISLAND_TEST_PIPE", std::env::var("LYRICISLAND_TEST_PIPE")
                .unwrap_or_else(|_| "LyricIsland.Native.Settings.v1".into()))
            .env("LYRICISLAND_NATIVE_DATA", &self.data)
            .env("DOTISLE_CENTER_IDLE_EXIT", "1")
            .current_dir(&self.base).spawn()
            .map_err(|e| { self.error = Some(format!("无法启动控制中心：{e}")); e }).ok();
    }
    fn reap_center(&mut self) {

        // Replay an open request that raced the clean idle exit, not a crash.
        const IDLE_EXIT: i32 = 35;
        if self.pending_page.is_none() {
            return;
        }
        let Some(status) = self.center_process.as_mut().and_then(|p| p.try_wait().ok().flatten()) else {
            return;
        };
        self.center_process = None;
        if status.code() == Some(IDLE_EXIT) {
            // The idle exit raced an open request, so the replay must show the
            // window immediately instead of starting another warm hidden copy.
            self.launch_center(false);
            self.arm_center_verify(false);
        }
    }
    fn terminate_child(slot: &mut Option<std::process::Child>) {
        if let Some(mut child) = slot.take() {
            let _ = child.kill();
            let _ = child.wait();
        }
    }
    fn ensure_widget_host(&mut self) {
        if self.demo { return; }

        let mail = self.flag("MailExtensionEnabled", true) && self.data.join("mail-account.dpapi").is_file();
        let desktop = self.widgets.as_ref().is_some_and(|widgets| !widgets.desktop.items.is_empty());
        if !mail && (!desktop || widget_metrics::host_running(&self.data)) { return; }
        if self.center_process.as_mut().is_some_and(|p|p.try_wait().ok().flatten().is_none()) { return; }
        if self.last_widget_host.elapsed() < Duration::from_secs(5) { return; }
        self.last_widget_host = Instant::now();
        self.launch_center(true);
    }

    fn sync_widget_runtime(&mut self) {
        if !self.flag("WidgetSystemEnabled", true) {
            if let Some(widgets) = self.widgets.take() {
                self.legacy_weather_city = widgets.weather_city().map(str::to_owned);
            }
            if self.pending_page.as_deref() == Some("widgets") {
                self.pending_page = Some("overview".into());
                self.pending_center_action = Value::Null;
            }
        } else if self.widgets.is_none() {
            self.widgets = Some(Box::new(widget_system::Runtime::new(&self.data, self.demo)));
            self.legacy_weather_city = None;
            self.last_widget_host = Instant::now() - Duration::from_secs(5);
            self.ensure_widget_host();
        }
    }
    /// Register the configured quick-reminder hotkey. The previous binding is
    /// removed first; a conflict is reported so the caller can roll the setting back.
    unsafe fn register_hotkey(&self) -> std::result::Result<(), String> {
        let _ = UnregisterHotKey(Some(self.hwnd), 1);
        let name = self.settings["QuickReminderHotkey"].as_str().unwrap_or("");
        let Some((mods, vk)) = hotkey_code(name) else {
            return Ok(());
        };
        RegisterHotKey(Some(self.hwnd), 1, mods | MOD_NOREPEAT, vk)
            .map_err(|e| format!("快捷键注册失败，可能已被其他程序占用：{e}"))
    }
    fn quick_preview(&mut self, text: &str) -> Value {
        self.quick_preview_inner(text, None)
    }
    fn quick_preview_inner(&mut self, text: &str, fixed_token: Option<&str>) -> Value {
        if self.demo {
            return json!({"success":true,"previewToken":fixed_token.unwrap_or("demo"),"date":self.todo_now.date,"time":self.todo_now.time,"title":"演示","expiresAt":0,"minutePrecision":true});
        }
        let now = todos::Now::local();
        match quick_reminder::parse(text, &now) {
            Ok(draft) => {
                self.quick.retain(|p| p.expires > Instant::now());
                if self.quick.len() >= 8 {
                    self.quick.remove(0);
                }
                let epoch = std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .unwrap_or_default()
                    .as_secs();
                let token = fixed_token.map(str::to_owned).unwrap_or_else(|| format!(
                    "qr-{}-{}",
                    std::process::id(),
                    epoch * 1000 + self.quick.len() as u64
                ));
                self.quick.push(QuickPreview {
                    token: token.clone(),
                    title: draft.title.clone(),
                    date: draft.date.clone(),
                    time: draft.time.clone(),
                    expires: Instant::now() + Duration::from_secs(120),
                });
                json!({"success":true,"previewToken":token,"date":draft.date,"time":draft.time,"title":draft.title,"expiresAt":epoch+120,"minutePrecision":true,"message":format!("将在 {} {} 提醒",draft.date,draft.time)})
            }
            Err(e) => json!({"success":false,"code":e.code,"message":e.message}),
        }
    }
    fn quick_commit(&mut self, token: &str, request: &str) -> Value {
        let request = request.trim();
        if request.is_empty() || request.len() > 120 {
            return json!({"success":false,"message":"缺少提交标识"});
        }
        if let Some((_, id)) = self.quick_commits.iter().find(|(r, _)| r == request) {
            return json!({"success":true,"id":id,"todos":self.todos.list(&self.todo_now),"message":"已创建提醒"});
        }
        if self.demo {
            return json!({"success":true,"id":"demo"});
        }
        let now = todos::Now::local();
        let Some(preview) = self.quick.iter().find(|p| p.token == token) else {
            return json!({"success":false,"message":"预览已过期，请重新解析"});
        };
        if preview.expires <= Instant::now() {
            return json!({"success":false,"message":"预览已过期，请重新解析"});
        }
        if format!("{} {}", preview.date, preview.time) <= format!("{} {}", now.date, now.time) {
            return json!({"success":false,"message":"提醒时间已到，请重新解析"});
        }
        let (title, date, time) = (
            preview.title.clone(),
            preview.date.clone(),
            preview.time.clone(),
        );
        match self
            .todos
            .save(&json!({"title":title,"content":"","date":date,"time":time,"daily":false}))
        {
            Ok(id) => {
                self.quick.retain(|p| p.token != token);
                self.quick_commits.push((request.into(), id.clone()));
                if self.quick_commits.len() > 32 {
                    self.quick_commits.remove(0);
                }
                json!({"success":true,"id":id,"todos":self.todos.list(&self.todo_now),"message":"已创建提醒"})
            }
            Err(e) => json!({"success":false,"message":e}),
        }
    }
    fn on_lock(&mut self) {
        if self.session_locked {
            return;
        }
        self.session_locked = true;
        self.reminder_plugins.break_session();
        for kind in reminder_plugins::Kind::ALL { self.alerts.remove_pending(kind.alert_key()); }
        if !self.flag("FocusPauseOnLock", false) { return; }
        self.advance_timers(Instant::now());
        self.lock_generation = self.lock_generation.wrapping_add(1);
        match self.timers.pause_for_lock(self.lock_generation) {
            Ok(ids) if !ids.is_empty() => {
                self.focus_resume = Some(FocusResume {
                    generation: self.lock_generation,
                    ids,
                    prompted: false,
                })
            }
            Ok(_) => {}
            Err(e) => self.error = Some(e),
        }
        self.last_awake = awake_ms();
    }
    fn on_unlock(&mut self) {
        if !self.session_locked {
            return;
        }
        self.session_locked = false;
        self.last_awake = awake_ms();
        if !self.flag("FocusPauseOnLock", false) {
            self.focus_resume = None;
            return;
        }
        let Some(mut resume) = self.focus_resume.take() else {
            return;
        };
        let reason = format!("lock:{}", resume.generation);
        resume.ids.retain(|id| {
            self.timers.items.iter().any(|t| {
                &t.id == id
                    && !t.running
                    && !t.finished
                    && t.pause_reason.as_deref() == Some(reason.as_str())
            })
        });
        if resume.ids.is_empty() {
            return;
        }
        let notice = notifications::Notice {
            app_id: "LyricIsland.Focus".into(),
            app_name: "专注".into(),
            title: format!("继续刚才的 {} 项专注？", resume.ids.len()),
            body: "点击打开计时页，可逐项继续或暂不。".into(),
            icon: None,
            source_id: None,
        };
        self.enqueue(Queued {
            notice,
            todo: Some(format!("focus:{}", resume.generation)),
            chime: false,
        });
        resume.prompted = true;
        self.focus_resume = Some(resume);
    }
    fn fire_rule_hits(&mut self, hits: &[app_rules::Hit]) {
        let (title, body) = if hits.len() == 1 {
            (hits[0].1.clone(), hits[0].2.clone())
        } else {
            (
                format!("{} 条应用提醒", hits.len()),
                hits.iter()
                    .map(|(_, name, message)| format!("{name}：{message}"))
                    .collect::<Vec<_>>()
                    .join("\n"),
            )
        };
        let notice = notifications::Notice {
            app_id: "LyricIsland.AppRule".into(),
            app_name: "应用提醒".into(),
            title,
            body: body.clone(),
            icon: None,
            source_id: None,
        };
        self.enqueue(Queued {
            notice: notice.clone(),
            todo: Some(format!("rule:{}", hits[0].0)),
            chime: true,
        });
        if self.flag("NotificationHistoryEnabled", true) {
            for (id, name, message) in hits {
                self.history.record(
                    "automation",
                    "LyricIsland.AppRule",
                    name,
                    name,
                    message,
                    Some(id.clone()),
                    None,
                );
            }
        }
    }
    /// One shared foreground listener for F05/F06. Enter events are consumed even
    /// while notifications are paused so they are never replayed later.
    unsafe fn poll_app_rules(&mut self) {
        let entry = self.flag("AppEntryRemindersEnabled", false);
        let usage = self.flag("AppUsageRemindersEnabled", false);
        if !entry && !usage {
            return;
        }
        let now = todos::Now::local();
        if now.date != self.usage_date {
            self.rules.roll_day(&now.date);
            self.usage_date = now.date.clone();
        }
        let allowed = !self.flag("PauseNotifications", false);
        let mut hits: Vec<app_rules::Hit> = vec![];
        if let Some((path, segment)) = self.foreground.poll() {
            if entry {
                hits.extend(
                    self.rules
                        .enter_hits(&path, segment, &now.date, &now, allowed),
                );
            }
        }
        let awake = awake_ms();
        if usage {
            if let Some(path) = self.foreground.path.clone() {
                let delta = if self.session_locked || !allowed {
                    0
                } else {
                    awake.saturating_sub(self.last_awake).min(2000)
                };
                if delta > 0 {
                    self.rules.accumulate(&path, delta, &now.date);
                }
                if allowed && !self.session_locked {
                    hits.extend(self.rules.due_usage(&path, &now.date));
                }
            }
        }
        self.last_awake = awake;
        if !hits.is_empty() {
            self.fire_rule_hits(&hits);
        }
        if self.last_rules_checkpoint.elapsed() >= Duration::from_secs(60) {
            self.last_rules_checkpoint = Instant::now();
            if usage {
                if let Err(e) = self.rules.persist_usage() {
                    self.error = Some(e);
                }
            }
        }
    }
    fn save(&mut self) -> std::result::Result<(), String> {
        #[cfg(test)]
        if self.demo && self.persist_demo_settings {
            return io::save_settings(&self.data.join("settings.json"), &self.settings);
        }
        if self.demo {
            return Ok(());
        }
        io::save_settings(&self.data.join("settings.json"), &self.settings)
    }
    fn compact_secondary_for(&self) -> String {
        if self.mini() {
            return String::new();
        }
        compact::normalize_line(lyric_presentation::translation(
            &self.snapshot,
            self.flag("CompactTranslation", true),
        ))
    }
    fn refresh_lyric_translation(&mut self) {
        let now = Instant::now();
        self.compact_secondary = self.compact_secondary_for();
        self.dirty |= self.compact_translation_motion.update(&self.compact_secondary, now);
        let text = lyric_presentation::translation(&self.snapshot, self.flag("Translation", true));
        self.dirty |= self.card_translation_motion.update(text, now);
    }
    fn compact_base(&self) -> f64 {
        self.settings["CompactWidth"]
            .as_f64()
            .unwrap_or(260.)
            .clamp(140., 480.)
    }
    /// Size the collapsed capsule from the glyph advances and the painted insets.
    unsafe fn measure_compact_layout(&mut self) -> Result<(f64, f64)> {
        if self.taskbar_mode() {
            return Ok((self.taskbar_width(), 38.));
        }
        let base = self.compact_base();
        let font = self.settings["FontSize"].as_f64().unwrap_or(12.5);
        let font = if self.mini() {
            compact::mini_font_size(font)
        } else {
            font
        };
        let a1_compact = self.selected == "music"
            && !self.mini()
            && self.settings["ClassicCapsuleMaterial"].as_str() != Some("LightField")
            && !self.flag("DynamicColorHighContrast", false);
        let has_live_lyric = self.snapshot["frame"]["currentLine"].as_str().is_some_and(|line| !line.trim().is_empty());
        let double = !self.mini() && compact::second_line(
            self.selected == "music",
            &self.compact_secondary,
            has_live_lyric,
            a1_compact,
        );
        let scale = GetDpiForWindow(self.hwnd).max(96) as f64 / 96.;
        let height = compact::collapsed_height(self.mini());
        let auto = self.selected == "music" && self.flag("AutoCompactWidth", false);
        let target = if auto {
            let mini = self.mini();
            let secondary_size = (font * 0.78).clamp(9., 11.5);
            let mut widest = 0.;
            if let Some(r) = self.renderer.as_mut() {
                r.set_font_family(
                    self.settings["IslandFontFamilyRender"]
                        .as_str()
                        .unwrap_or("Noto Sans SC"),
                );
                if a1_compact && !has_live_lyric {
                    let track = &self.snapshot["track"];
                    let title = track["title"].as_str().unwrap_or("");
                    let artist = track["artist"].as_str().unwrap_or("");
                    widest = r.measure_line_weighted(title, font, 600)?;
                    if !artist.is_empty() {
                        widest += 8. + r.measure_line(&artist, (font * 0.9).clamp(10., 13.))?;
                    }
                } else {
                    // The compact lyric paints at weight 500; measuring its default
                    // 400 face under-sized the capsule and left an ellipsis. A1 clamps
                    // its lyric to 12..=14.5, so measure that actual face.
                    let lyric_font = if mini { font } else { compact::classic_lyric_size(font, a1_compact, double) };
                    let weight = if a1_compact || lyric_font >= 19. { 600 } else { 500 };
                    widest = r.measure_line_weighted(&self.lyric, lyric_font, weight)?;
                    if double {
                        widest = widest.max(r.measure_line(&self.compact_secondary, secondary_size)?);
                    }
                }
            }
            let (left, right) = compact::text_insets(a1_compact);
            (widest + if self.mini() { 48. } else { left + right + 4. }).clamp(
                140.,
                self.settings["AutoCompactMaxWidth"]
                    .as_f64()
                    .unwrap_or(420.)
                    .clamp(140., 480.),
            )
        } else {
            base
        };
        // Land the edges on the physical pixel grid so the final capsule is crisp.
        // Round up, never down: a hair narrower than the measured line would make
        // text layout add an ellipsis. Keep the current target when a measurement
        // differs by less than two physical pixels in either direction.
        let round_up = |v: f64| (v * scale).ceil() / scale;
        let mut target = round_up(target);
        if auto && (target - self.compact_size.width_target).abs() < 2. / scale {
            target = self.compact_size.width_target;
        }
        Ok((target, round_up(height)))
    }
    fn apply_compact_target(&mut self, target: f64, height: f64) {
        if self.mini() {
            self.compact_size
                .target_mini(target, height, self.flag("Animation", true));
        } else {
            self.compact_size
                .target(target, height, self.flag("Animation", true));
        }
        self.layout
            .set_compact(self.compact_size.width, self.compact_size.height);
        self.dirty = true;
    }
    #[cfg(test)]
    unsafe fn update_compact_layout(&mut self) -> Result<()> {
        let (target, height) = self.measure_compact_layout()?;
        self.apply_compact_target(target, height);
        self.layout
            .set_compact(self.compact_size.width, self.compact_size.height);
        Ok(())
    }
    /// Queue a banner. Reminders are never dropped silently: when the queue is
    /// full an older notification gives way, and a notification is refused
    /// rather than evicting a pending reminder.
    fn enqueue(&mut self, q: Queued) {
        if q.todo.is_none() {
            let signature = format!("{}|{}|{}", q.notice.app_id, q.notice.title, q.notice.body);
            let now = self.start.elapsed().as_secs_f64();
            let showing = self
                .banner
                .notice
                .as_ref()
                .map(|n| format!("{}|{}|{}", n.app_id, n.title, n.body));
            if showing.as_deref() == Some(signature.as_str()) {
                return;
            }
            if self
                .last_notice
                .as_ref()
                .is_some_and(|(seen, at)| *seen == signature && now - *at < 6.)
            {
                return;
            }
            self.last_notice = Some((signature, now));
        }
        let limit = if q.todo.is_some() { 32 } else { 8 };
        while self.queue.len() >= limit {
            match self.queue.iter().position(|e| e.todo.is_none()) {
                Some(i) => {
                    self.queue.remove(i);
                }
                None => {
                    if q.todo.is_none() {
                        return;
                    }
                    break;
                }
            }
        }
        self.queue.push_back(q);
    }
    fn enqueue_todo(&mut self, t: &todos::Todo) {
        let body = if t.content.trim().is_empty() {
            if t.daily {
                "每日待办提醒".into()
            } else {
                "待办提醒".into()
            }
        } else {
            t.content.clone()
        };
        self.enqueue(Queued {
            notice: notifications::Notice {
                app_id: TODO_APP_ID.into(),
                app_name: "待办".into(),
                title: t.title.clone(),
                body: body.clone(),
                icon: None,
                source_id: None,
            },
            todo: Some(t.id.clone()),
            chime: true,
        });
        if self.flag("NotificationHistoryEnabled", true) {
            self.history.record(
                "todo",
                TODO_APP_ID,
                "待办",
                &t.title,
                &body,
                Some(t.id.clone()),
                None,
            );
        }
    }
    /// Only events that actually reached the user are kept: previews, paused
    /// notifications and whitelist rejects never get here.
    fn record_history(
        &mut self,
        kind: &str,
        notice: &notifications::Notice,
        todo_id: Option<String>,
    ) {
        if notice.app_id=="WeChat"{return}
        if self.flag("NotificationHistoryEnabled", true) {
            self.history.record(
                kind,
                &notice.app_id,
                &notice.app_name,
                &notice.title,
                &notice.body,
                todo_id,
                notice.source_id.as_deref().filter(|id| id.len() > 300 || *id != notice.app_id),
            );
        }
    }
    /// Drop a reminder banner that has not been presented yet, and close it if it
    /// is on screen. Called after a todo is completed or deleted.
    fn cancel_todo(&mut self, id: &str) {
        self.queue.retain(|e| e.todo.as_deref() != Some(id));
        if self.banner_todo.as_deref() == Some(id) {
            self.banner_todo = None;
            let (r, rad) = self.shape();
            self.banner.dismiss(
                r,
                rad,
                self.start.elapsed().as_secs_f64(),
                self.flag("Animation", true),
                self.base_needed(),
            );
        }
    }
    fn poll(&mut self) {
        if self.plugins.refresh(false){self.refresh_components();self.dirty=true;if let Some(wake)=&self.settings_wake{wake.signal();}}
        let previous = self.snapshot.clone();
        let sampled = Instant::now();
        let interval = sampled.saturating_duration_since(self.last_poll);
        self.last_poll = sampled;
        if let Some(b) = &self.backend {
            self.snapshot = b.snapshot(self.cover_version);
        }
        self.lyric_fill.observe(&previous, &self.snapshot, sampled, interval);
        if self.seeking
            && (previous["track"]["id"] != self.snapshot["track"]["id"]
                || previous["track"]["sourceApp"] != self.snapshot["track"]["sourceApp"])
        {
            self.seeking = false;
            self.pressed = 0;
        }
        let failed = &self.snapshot["mediaCommand"];
        if failed["state"] == "failed" && failed != &previous["mediaCommand"] {
            if let Some(error) = failed["error"].as_str() {
                self.show_notice(
                    notifications::Notice {
                        app_id: "LyricIsland.System.Seek".into(),
                        app_name: "点屿".into(),
                        title: "播放操作未完成".into(),
                        body: error.to_string(),
                        icon: None,
                        source_id: None,
                    },
                    true,
                    None,
                    false,
                );
            }
        }
        if previous["track"]["id"] != self.snapshot["track"]["id"]
            || previous["sourceId"] != self.snapshot["sourceId"]
        {
            if self.snapshot["track"].is_object() {
                self.track_start = Instant::now();
            }
            if let Some(queue) = self.music_queue.as_mut() {
                // The open action targets one concrete source. If the track or the
                // source changed under the card, that target is stale: drop the
                // binding and any rows the old source produced.
                if queue.track_id != self.snapshot["track"]["id"].as_str().unwrap_or("") || queue.source_id != self.snapshot["sourceId"].as_str().unwrap_or("") {
                    queue.source_id = self.snapshot["sourceId"].as_str().unwrap_or("").into();
                    queue.track_id = self.snapshot["track"]["id"].as_str().unwrap_or("").into();
                    queue.items.clear();
                    queue.scroll = 0.;
                    queue.scroll_target = 0.;
                    queue.message = None;
                    self.music_queue_at = Instant::now();
                    self.pressed = 0;
                    self.press_binding = Default::default();
                }
            }
            self.cover_loader.cancel();
            self.pending_cover = None;
            self.cover_preview = None;
            if let Some(r) = &mut self.renderer {
                r.clear_track_cover();
            }
            self.sync_bottom_material();
            self.dirty = true;
        }
        // Desktop widget lyrics must follow the island frame: wake the settings process so
        // its poll loop refreshes the second-hand snapshot right away instead of waiting out
        // its cadence (widget lyrics used to trail the island by hundreds of milliseconds).
        if !self.foreground_fullscreen && self.snapshot["frame"] != previous["frame"] {
            if let Some(wake) = &self.settings_wake {
                wake.signal();
            }
        }
        let version = self.snapshot["coverVersion"].as_u64().unwrap_or(0);
        if version != self.cover_version {
            self.cover_version = version;
            self.cover_preview = None;
            let cover = match self.snapshot.get_mut("cover").map(Value::take) {
                Some(Value::String(encoded)) => Some(encoded),
                _ => None,
            };
            self.cover_loader.request(version, cover);
        }
        let lyric = compact::normalize_line(compact::primary(&self.snapshot));
        if lyric != self.lyric {
            let t = (self.lyric_start.elapsed().as_secs_f64() / 0.24).min(1.);
            self.outgoing_opacity = 1. - (1. - t).powi(4);
            self.outgoing_y = 5. * (1. - t).powi(4);
            self.previous_lyric = std::mem::replace(&mut self.lyric, lyric);
            self.lyric_start = Instant::now();
        }
        self.refresh_lyric_translation();
        let playing = self.snapshot["isPlaying"] == true;
        if playing != self.activity.playing {
            self.activity.retarget(
                playing,
                self.start.elapsed().as_secs_f64() * 1000.,
                self.flag("Animation", true),
            );
        }
        let duration = self.snapshot["track"]["durationSeconds"]
            .as_f64()
            .unwrap_or(0.);
        self.progress.update(
            self.start.elapsed().as_secs_f64(),
            self.snapshot["track"]["id"].as_str().unwrap_or(""),
            self.snapshot["positionSeconds"].as_f64().unwrap_or(0.),
            duration,
            playing,
            self.flag("Animation", true),
        );
        if self.seeking && previous["track"]["id"] != self.snapshot["track"]["id"] {
            self.seeking = false;
        }
        if !self.demo {
            let valid = self.snapshot["track"]["title"]
                .as_str()
                .is_some_and(|s| !s.trim().is_empty())
                && !self.snapshot["track"]["id"]
                    .as_str()
                    .unwrap_or("")
                    .ends_with("|ProcessFallback");
            let flag = self.practice.is_some()
                || self.flag("IslandKeepVisibleEnabled", false)
                || self.taskbar_always_show()
                || island_needed(
                valid,
                self.snapshot["isPlaying"] == true,
                self.flag("HideWhenPaused", true),
                self.active_tasks(),
                self.banner.visible() || self.osd_banner.visible() || self.alerts.visible() || self.alerts.pending() || self.updates.busy(),
                !self.queue.is_empty(),
                self.held,
                self.manual_until.is_some_and(|t| Instant::now() < t),
            );
            let mut wanted = flag;
            if valid {
                self.missing_since = None;
            } else if !flag {
                let since = self.missing_since.get_or_insert(Instant::now());
                wanted = self.display_wanted && since.elapsed() < Duration::from_millis(600);
            }
            if wanted != self.display_wanted {
                self.display_wanted = wanted;
                if wanted {
                    self.hide_at = None;
                    if !self.user_hidden && !self.banner.visible() {
                        self.fade(1.);
                    }
                } else {
                    self.held = false;
                    self.retarget(false);
                    if !self.banner.visible() {
                        self.hide_at = Some(
                            Instant::now()
                                + Duration::from_millis(if self.flag("Animation", true) {
                                    220
                                } else {
                                    0
                                }),
                        );
                    }
                }
            }
        }
        // A paused instrumental track keeps the same lyric frame after a seek.
        self.dirty |= previous["track"] != self.snapshot["track"]
            || previous["isPlaying"] != self.snapshot["isPlaying"]
            || previous["frame"] != self.snapshot["frame"]
            || previous["coverVersion"] != self.snapshot["coverVersion"]
            || (self.snapshot["isPlaying"] != true
                && previous["positionSeconds"] != self.snapshot["positionSeconds"]);
    }
    fn active_tasks(&self) -> bool {
        self.timers.items.iter().any(|t| t.running && !t.finished)
            || (self.updates.busy() && !self.update_card_deleted)
            || self.plugins.has_island_plugins()
            || self.agent_visible()
    }
    fn resident_idle(&self) -> bool {
        // Visible but idle; only pacing uses this state.
        (self.flag("IslandKeepVisibleEnabled", false) || self.taskbar_always_show())
            && self.snapshot["isPlaying"] != true
            && !self.active_tasks()
            && !self.updates.busy()
            && !self.banner.visible() && !self.osd_banner.visible()
            && !self.alerts.visible() && !self.alerts.pending() && self.queue.is_empty()
    }
    fn base_needed(&self) -> bool {
        let valid = self.snapshot["track"]["title"]
            .as_str()
            .is_some_and(|s| !s.trim().is_empty())
            && !self.snapshot["track"]["id"]
                .as_str()
                .unwrap_or("")
                .ends_with("|ProcessFallback");
        self.practice.is_some()
            || self.flag("IslandKeepVisibleEnabled", false)
            || self.taskbar_always_show()
            || island_needed(
            valid,
            self.snapshot["isPlaying"] == true,
            self.flag("HideWhenPaused", true),
            self.active_tasks(),
            false,
            false,
            self.held,
            self.manual_until.is_some_and(|t| Instant::now() < t),
        )
    }
    fn finish_transient(&mut self) {
        if !self.banner.visible()
            && !self.osd_banner.visible()
            && !self.alerts.visible()
            && !self.alerts.pending()
            && self.queue.is_empty()
            && (self.restore_hidden || !self.base_needed())
        {
            self.display_wanted = false;
            self.missing_since = None;
            self.hide_at = None;
            if self.restore_hidden {
                self.restore_hidden = false;
                self.enter_hidden_edge();
            } else if self.transition.is_some() || self.island_morph.active() {
                // Do not zero the window while a card morph is still on screen;
                // retry the fade from hide_at once the transition has settled.
                self.hide_at = Some(Instant::now() + Duration::from_millis(600));
            } else {
                self.fade(0.);
                self.opacity = 0.;
            }
            self.dirty = true;
        }
    }
    fn weather_city(&self) -> &str {
        let city = self.settings["WeatherCity"].as_str().unwrap_or("").trim();
        if !city.is_empty() {
            return city;
        }
        self.widgets.as_ref().and_then(|widgets| widgets.weather_city())
            .or(self.legacy_weather_city.as_deref()).unwrap_or_default()
    }
    fn show_greeting(&mut self) {
        if self.user_hidden||self.flag("PauseNotifications",false){return}
        let local=unsafe{windows::Win32::System::SystemInformation::GetLocalTime()};
        let title=match local.wHour{5..=10=>"早上好",11..=13=>"中午好",14..=17=>"下午好",18..=22=>"晚上好",_=>"夜深了"};
        let usage=self.screen_time.snapshot();
        let yesterday=usage["yesterdayMs"].as_u64().map(|v|format!("昨日用机 {}",screen_time::duration(v))).unwrap_or("昨日暂无用机记录".into());
        let weather=&self.shared_widget_data.value["island-weather"];
        let detail=if let Some(t)=weather["temperature"].as_f64().filter(|_|weather["stale"]!=true){
            let city=weather["city"].as_str().unwrap_or("");let condition=weather_description(weather["code"].as_u64().unwrap_or(255));
            let range=match(weather["high"].as_f64(),weather["low"].as_f64()){(Some(h),Some(l))=>format!(" · {l:.0}°–{h:.0}°"),_=>String::new()};
            format!("{city} · {condition} {t:.0}°{range}")
        }else if self.weather_city().is_empty(){"设置城市，开启今日天气".into()}else{"今日天气暂不可用".into()};
        let mut alert=capsule_alert::Alert::new("greeting".into(),"Sun",title.into(),format!("{yesterday}\n{detail}"));
        alert.width=432.;alert.height=104.;alert.hold=8.;self.alerts.enqueue(alert);
    }
    fn enqueue_device(&mut self,event:&devices::Event){
        self.widget_metrics.refresh_wireless();
        let telemetry=self.device_watch.lookup(&event.key);
        let id=telemetry.map(|d|d.id.as_str()).unwrap_or(&event.key);
        let name=telemetry.map(|d|d.name.as_str()).unwrap_or(&event.label);
        let level=telemetry.and_then(|d|d.battery_percent);
        // A connected peripheral already below the warning threshold keeps its red A2 state.
        let low=event.connected&&level.is_some_and(|v|v<20);
        self.alerts.enqueue(capsule_alert::Alert::device(id,event.kind.key(),name,event.connected,level,low));
    }
    fn music_controls_visible(&self) -> bool {
        let ml = layout::MusicLayout::from_setting(
            self.settings["MusicExpandedLayout"]
                .as_str()
                .unwrap_or("SideBySide"),
        );
        self.music_custom.enabled
            || lyric_core::music_layout::immersion_amount(ml, self.music_mix, self.music_custom.enabled) < 0.999
            || ((self.cursor_inside || self.seeking || self.pressed > 0)
                && self.music_controls.value > 0.08)
    }
    /// Card actions become real only after the shared card transform has finished
    /// moving and the content has fully arrived. Until then the card still owns the
    /// pointer (so it cannot click the desktop through a visible surface), but it
    /// exposes no action that may have just slid in from elsewhere.
    fn card_actions_ready(&self) -> bool {
        self.expanded
            && motion::content_weights(self.frame).0 >= 0.999
            && self.transition.is_none()
            && !self.island_morph.active()
            && !self.switching
            && self.music_start.is_none()
            && !self.swipe.is_some_and(|s| s.active)
    }
    /// Convert a window point to the same local card coordinates the renderer uses:
    /// centered fit, live switch/swipe translation and content lift. This is shared
    /// by every card painter and hit test so a control can never be hit at its
    /// settled position while it is painted somewhere else.
    fn card_content_point(&self, x: f64, y: f64, shape: Rect) -> Option<(f64, f64)> {
        let card = self.layout.card;
        if card.w <= 0. || card.h <= 0. {
            return None;
        }
        let scale = (shape.w / card.w).min(shape.h / card.h);
        if !scale.is_finite() || scale <= 0.0001 {
            return None;
        }
        let tx = shape.x + (shape.w - card.w * scale) / 2.;
        let ty = shape.y + (shape.h - card.h * scale) / 2.;
        let lx = (x - tx) / scale - self.slide.value - self.swipe_offset();
        let ly = (y - ty) / scale - self.frame.content_offset_y;
        Rect::new(0., 0., card.w, card.h).contains(lx, ly).then_some((lx, ly))
    }
    fn hit(&self, x: f64, y: f64) -> i32 {
        if self.island_suppressed() || self.opacity < 0.01 {
            return -1;
        }
        if self.alerts.visible(){
            let(r,rad,_)=self.alerts.banner.presentation(self.start.elapsed().as_secs_f64());
            if !inside_round_rect(r,rad,x,y) { return -1; }
            if self.alerts.active.as_ref().is_some_and(|a| a.hydration.is_some()) {
                if self.alerts.banner.open {
                    if let Some(g) = capsule_alert::WaterLayout::in_card(r) {
                        if g.record.contains(x,y) { return 61; }
                        if g.later.contains(x,y) { return 60; }
                    }
                }
                return -1;
            }
            if self.alerts.active.as_ref().is_some_and(|a| matches!(a.icon.as_str(),"WaterReminder"|"StandReminder")) {
                // Explicit "知道了" only: the reminder body is not a hidden dismiss target.
                return if self.alerts.banner.open
                    && capsule_alert::WellnessLayout::in_card(r).is_some_and(|g| g.dismiss.contains(x,y))
                {60} else {-1};
            }
            return 60;
        }
        if self.banner.visible() {
            let (r, radius, _) = self.banner.presentation(self.start.elapsed().as_secs_f64());
            if !inside_round_rect(r, radius, x, y) {
                return -1;
            }
            return if Rect::new(r.x + r.w - 32., r.y + 6., 26., 26.).contains(x, y) {
                11
            } else {
                12
            };
        }
        if !self.mini()
            && !self.expanded
            && self.separated_satellite()
            && self.layout.satellite().contains(x, y)
        {
            return 20;
        }
        let (shape, radius) = self.shape();
        if !inside_round_rect(shape, radius, x, y) {
            return -1;
        }
        if self.mini() && !self.expanded {
            return 0;
        }
        if self.selected != "music" {
            if self.card_actions_ready() {
                let Some((x, y)) = self.card_content_point(x, y, shape) else {
                    return 0;
                };
                let w = self.layout.card.w;
                if self.practice.is_some() {
                    return if self.practice_step() == Some(PracticeStep::Move)
                        && gesture_practice::move_button(self.layout.card.h).contains(x, y) { 2 } else { 0 };
                }
                if self.selected == agent_island::ID {
                    return agent_island::hit(self.agent_view(),self.layout.card,x,y);
                }
                if self.a1_panel_shell() {
                    if self.selected == resident::ID {
                        if layout::a1_close(w).contains(x, y) { return resident::COLLAPSE; }
                        return layout::a1_resident_buttons(w).into_iter()
                            .find(|(_, rect, _)| rect.contains(x, y))
                            .map_or(0, |(id, _, _)| id);
                    }
                    if self.selected == "update" {
                        if layout::a1_close(w).contains(x, y) { return 51; }
                        if let Some((id, rect, _)) = layout::a1_update_secondary(w, self.layout.card.h, self.updates.phase()) {
                            if rect.contains(x, y) { return id; }
                        }
                        if self.panel.as_ref().is_some_and(|p| !p.tasks.is_empty())
                            && layout::a1_update_primary(w, self.layout.card.h).contains(x, y)
                        {
                            return 50;
                        }
                        return 0;
                    }
                    if self.selected == "todos" {
                        return self.todo_work_hit(x, y);
                    }
                    if self.selected.starts_with("plugin:") {
                        if layout::a1_close(w).contains(x, y) { return layout::ACTIVITY_CLOSE; }
                        if layout::a1_plugin_refresh(w, self.layout.card.h).contains(x, y) { return 81; }
                        return 0;
                    }
                    if layout::a1_close(w).contains(x, y) { return layout::ACTIVITY_CLOSE; }
                    for (id, rect) in layout::a1_timer_buttons(w, self.layout.card.h) {
                        if rect.contains(x, y) { return id; }
                    }
                    return 0;
                }
                if self.selected == resident::ID {
                    if layout::activity_close(w).contains(x, y) { return resident::COLLAPSE; }
                    return resident::buttons(w).into_iter().find(|(_, rect, _)| rect.contains(x, y))
                        .map_or(0, |(id, _, _)| id);
                }
                if self.selected != "update" && layout::activity_close(w).contains(x, y) {
                    return layout::ACTIVITY_CLOSE;
                }
                if self.selected == "update" {
                    if self.updates.phase() == "available" && layout::update_skip(w).contains(x, y)
                    {
                        return 52;
                    }
                    if self.panel.as_ref().is_some_and(|p| !p.tasks.is_empty())
                        && layout::update_primary(w, self.layout.card.h).contains(x, y)
                    {
                        return 50;
                    }
                    if layout::update_close(w).contains(x, y) {
                        return 51;
                    }
                } else if self.selected == "todos" {
                    let count = self.panel.as_ref().map(|p| p.tasks.len()).unwrap_or(0);
                    if let Some(i) = layout::todo_hit(w, self.layout.card.h, count, self.todo_scroll, x, y) {
                        return 1000 + i as i32;
                    }
                    if layout::todo_footer(w, self.layout.card.h).contains(x, y) {
                        return 7;
                    }
                } else if !self.selected.starts_with("plugin:") {
                    for (id, rect) in layout::timer_buttons(w, self.layout.card.h) {
                        if rect.contains(x, y) {
                            return id;
                        }
                    }
                }
            }
            return 0;
        }
        if self.layout.is_taskbar()
            && !self.expanded
            && self.selected == "music"
            && self.snapshot["track"].is_object()
            && self.hover >= 0
            && motion::content_weights(self.frame).1 > 0.1
        {
            for (id, r) in layout::taskbar_widget_buttons(self.layout.capsule) {
                if r.contains(x, y) {
                    return id;
                }
            }
            return 0;
        }
        if !self.mini()
            && motion::content_weights(self.frame).1 > 0.1
            && self
                .layout
                .compact_cover(unsafe { GetDpiForWindow(self.hwnd).max(96) as f64 / 96. })
                .contains(x, y)
        {
            return 1;
        }
        if self.card_actions_ready() {
            let Some((x, y)) = self.card_content_point(x, y, shape) else {
                return 0;
            };
            if self.music_queue.is_some() { return self.music_queue_hit(x, y); }
            if !self.music_custom.enabled && self.custom_from.is_none()
                && lyric_core::music_layout::shows_music_console(self.music_mix) {
                let [console, lyrics] = lyric_core::music_layout::music_console_tabs(self.layout.card.w);
                if console.contains(x, y) { return lyric_core::music_layout::MUSIC_CONSOLE_TAB; }
                if lyrics.contains(x, y) { return lyric_core::music_layout::MUSIC_LYRICS_TAB; }
                if self.flag("MusicClickOpenApp", false) && self.snapshot["track"]["sourceApp"].is_string()
                    && Rect::new(17., 13., 104., 24.).contains(x, y) { return 13; }
            }
            let g = self.music_geometry();
            if self.music_controls_visible() && volume::popup_visible(self.hover, self.pressed) && g.volume_rail.w > 0. {
                let rail = g.volume_rail;
                if g.volume_hit.contains(x, y) {
                    return if x >= rail.x - 6. && x <= rail.x + rail.w + 6. && self.volume.level.is_some() {
                        volume::RAIL
                    } else {
                        volume::BUTTON
                    };
                }
                if let Some((_, button)) = g.buttons.iter().find(|(id, _)| *id == volume::BUTTON) {
                    let center = button.y + button.h * 0.5;
                    let bridge = Rect::new(button.x, center.min(rail.y), button.w, (center - rail.y).abs());
                    if bridge.contains(x, y) { return volume::BUTTON; }
                }
            }
            if self.flag("MusicClickOpenApp", false)
                && if self.music_custom.enabled {
                    g.title.contains(x, y) || g.artist.contains(x, y)
                } else {
                    g.text_hit.contains(x, y)
                }
            {
                return 13;
            }
            if self.music_controls_visible() {
                // A blocked progress bar still answers: tapping it opens the enable flow instead
                // of pretending to drag, and the chip names the action in words.
                if g.progress_hit.w > 0. && self.seek_offer() {
                    if self.seek_confirm {
                        let (cancel, confirm) =
                            lyric_core::music_layout::seek_confirm_pair(g.seek_chip);
                        if cancel.contains(x, y) {
                            return 14;
                        }
                        if confirm.contains(x, y) {
                            return 15;
                        }
                    } else if g.seek_chip.contains(x, y) || g.progress_hit.contains(x, y) {
                        return 14;
                    }
                }
                if g.progress_hit.contains(x, y) {
                    return 10;
                }
                for (id, r) in g.buttons {
                    if id == 6 && !self.flag("TranslationButton", true) {
                        continue;
                    }
                    if r.w <= 0. || (self.a1_music() && id == 2) {
                        continue;
                    }
                    if r.contains(x, y) {
                        return id;
                    }
                }
            }
            if g.cover.contains(x, y) {
                return 1;
            }
        }
        0
    }
    unsafe fn sync_input_region(&mut self) -> Result<()> {
        self.sync_input_region_at(self.start.elapsed().as_secs_f64())
    }
    unsafe fn sync_input_region_at(&mut self, now: f64) -> Result<()> {
        // The click-through visual HWND retains the complete GPU surface, including
        // shadows. This separate, undrawn HWND receives input only inside the
        // animated contour. No alpha readback or cursor polling is required.
        let morph = self.island_morph.presentation(now, self.layout.host);
        let hidden = self.hidden_edge() && !morph.active;
        let (r, radius) = if morph.active && !self.alerts.visible() && !self.banner.visible() {
            (morph.rect, morph.radius)
        } else if hidden {
            (self.hidden_edge_hit_rect(), 2.5)
        } else if self.alerts.visible(){
            let(r,rad,_)=self.alerts.banner.presentation(now);(r,rad)
        } else if self.banner.visible() {
            let (r, radius, _) = self.banner.presentation(now);
            (r, radius)
        } else if self.osd_banner.visible() {
            let (r, radius, _) = self.osd_banner.presentation(now);
            (r, radius)
        } else {
            self.shape()
        };
        let scale = GetDpiForWindow(self.hwnd).max(96) as f64 / 96.;
        let satellite = if hidden || morph.active {
            Rect::default()
        } else if !self.mini()
            && !self.expanded
            && !self.banner.visible()
            && !self.alerts.visible()
            && self.separated_satellite()
        {
            self.layout.satellite()
        } else {
            Rect::default()
        };
        let key = if !hidden && self.opacity < 0.01 {
            [0; 10]
        } else {
            [
                (r.x * scale).floor() as i32,
                (r.y * scale).floor() as i32,
                ((r.x + r.w) * scale).ceil() as i32,
                ((r.y + r.h) * scale).ceil() as i32,
                (radius * 2. * scale).round() as i32,
                (radius * 2. * scale).round() as i32,
                (satellite.x * scale) as i32,
                (satellite.y * scale) as i32,
                ((satellite.x + satellite.w) * scale) as i32,
                ((satellite.y + satellite.h) * scale) as i32,
            ]
        };
        if self.input_region == Some(key) {
            return Ok(());
        }
        let region = if key[4] > 0 {
            CreateRoundRectRgn(key[0], key[1], key[2], key[3], key[4], key[5])
        } else {
            CreateRectRgn(key[0], key[1], key[2], key[3])
        };
        if key[8] > key[6] {
            let other = CreateRoundRectRgn(
                key[6],
                key[7],
                key[8],
                key[9],
                (satellite.w * scale) as i32,
                (satellite.h * scale) as i32,
            );
            let _ = CombineRgn(Some(region), Some(region), Some(other), RGN_OR);
            let _ = DeleteObject(other.into());
        }
        if region.is_invalid() {
            return Err(windows::core::Error::from_thread());
        }
        if SetWindowRgn(self.hwnd, Some(region), false) == 0 {
            let _ = DeleteObject(region.into());
            return Err(windows::core::Error::from_thread());
        }
        self.input_region = Some(key);
        Ok(())
    }
    unsafe fn remember_position(&mut self) {
        let mut bounds = RECT::default();
        let _ = GetWindowRect(self.hwnd, &mut bounds);
        let monitor = MonitorFromWindow(self.hwnd, MONITOR_DEFAULTTONEAREST);
        let mut info = MONITORINFO {
            cbSize: std::mem::size_of::<MONITORINFO>() as u32,
            ..Default::default()
        };
        let _ = GetMonitorInfoW(monitor, &mut info);
        let w = info.rcWork;
        let scale = GetDpiForWindow(self.hwnd).max(96) as f64 / 96.;
        let cx = ((bounds.left + bounds.right) as f64 / 2. - w.left as f64)
            / (w.right - w.left).max(1) as f64;
        let tf = ((bounds.top - w.top) as f64 + 24. * scale)
            / ((w.bottom - w.top) as f64 - 40. * scale).max(1.);
        self.settings["CenterX"] = json!(cx.clamp(0.05, 0.95));
        self.settings["TopFraction"] = json!(tf.clamp(0.0, 0.95));
        if let Some(mon_id) = displays::monitor_id(monitor) {
            self.settings["Display"] = json!(mon_id);
        }
        let _ = self.save();
        let _ = self.position();
    }
    /// 指针按下并建立 `float_drag_arm`：偏移弹簧归零，缩放目标 0.985（按压回弹），
    /// 切到拖拽跟随弹簧 k=600 / c≈0.776。全程不移动窗口。
    fn begin_float_drag(&mut self) {
        use lyric_core::shared_motion::{DRAG_FOLLOW_DAMPING, DRAG_FOLLOW_STIFFNESS, DRAG_PRESS_SCALE};
        for s in [&mut self.drag_offset_x, &mut self.drag_offset_y] {
            s.snap(0.);
            s.stiffness = DRAG_FOLLOW_STIFFNESS;
            s.damping = DRAG_FOLLOW_DAMPING;
        }
        for s in [&mut self.drag_scale_x, &mut self.drag_scale_y] {
            s.stiffness = DRAG_FOLLOW_STIFFNESS;
            s.damping = DRAG_FOLLOW_DAMPING;
            s.target = DRAG_PRESS_SCALE;
        }
        self.dirty = true;
    }
    /// 原地液体拖拽：光标位移直接喂给 `elastic_drag`，只改画面弹簧目标；
    /// 窗口矩形、bounds 与位置记忆都不参与。向上位移按岛距屏幕顶的余量略作
    /// 收敛，避免整张卡被物理屏幕顶缘裁掉。
    fn update_float_drag(&mut self, dx: f64, dy: f64) {
        let (ox, oy, sx, sy) = lyric_core::shared_motion::elastic_drag(dx, dy);
        let oy = if oy < 0. {
            oy.max(-(self.island_top_gap() + 24.))
        } else {
            oy
        };
        self.drag_offset_x.target = ox;
        self.drag_offset_y.target = oy;
        self.drag_scale_x.target = sx;
        self.drag_scale_y.target = sy;
        self.dirty = true;
    }
    /// 松手 / 捕获丢失：偏移弹簧归零（画面回到原位），缩放目标设回 1.0，
    /// 切换到释放回弹弹簧 k=320 / c≈0.671；窗口从不移动。
    fn finish_float_drag(&mut self) {
        use lyric_core::shared_motion::{DRAG_RELEASE_DAMPING, DRAG_RELEASE_STIFFNESS, DRAG_REST_SCALE};
        for s in [&mut self.drag_offset_x, &mut self.drag_offset_y] {
            s.stiffness = DRAG_RELEASE_STIFFNESS;
            s.damping = DRAG_RELEASE_DAMPING;
            s.target = 0.;
        }
        for s in [&mut self.drag_scale_x, &mut self.drag_scale_y] {
            s.stiffness = DRAG_RELEASE_STIFFNESS;
            s.damping = DRAG_RELEASE_DAMPING;
            s.target = DRAG_REST_SCALE;
        }
        self.drag_moving = true;
        self.dirty = true;
    }
    fn step_edge_reveal(&mut self, in_zone: bool, inside: bool, now: Instant) {
        if self.hidden_edge() || self.hidden_mini_mode() {
            return;
        }
        if self.user_hidden && !self.edge_revealed {
            if in_zone {
                let since = *self.edge_hover_since.get_or_insert(now);
                if now.duration_since(since) >= Duration::from_millis(160) {
                    self.edge_revealed = true;
                    self.edge_hover_since = None;
                    self.edge_leave_since = None;
                    self.display_wanted = true;
                    unsafe {
                        let _ = self.position();
                    }
                    self.fade(1.);
                    self.dirty = true;
                }
            } else {
                self.edge_hover_since = None;
            }
        } else if self.edge_revealed {
            if inside || in_zone || self.expanded || self.banner.visible() || self.alerts.visible() {
                self.edge_leave_since = None;
            } else {
                let since = *self.edge_leave_since.get_or_insert(now);
                if now.duration_since(since) >= Duration::from_millis(900) {
                    self.edge_leave_since = None;
                    self.enter_hidden_edge();
                    self.dirty = true;
                }
            }
        }
    }
    unsafe fn close_update(&mut self) {
        let target = self.update_return.clone();
        self.updates.dismiss();
        self.select_component(&target, -1);
        self.refresh_components();
        self.held = false;
        self.retarget(false);
        self.manual_until = None;
        self.update_until = None;
    }
    unsafe fn toggle_island_visibility(&mut self, from_tray: bool) {
        if self.practice.is_some() && !(from_tray && self.user_hidden && self.practice_step() == Some(PracticeStep::Recover)) { return; }
        self.restore_hidden = false;
        if self.user_hidden {
            self.reveal_hidden_edge();
            if from_tray { self.practice_event(PracticeStep::Recover); }
        } else {
            self.enter_hidden_edge();
        }
        let _ = self.position();
    }
    unsafe fn activate(&mut self, id: i32) {
        if self.practice.is_some() && id != 2 {
            if id == 0 {
                match (self.practice_step(), self.expanded) {
                    (Some(PracticeStep::ClickExpand), false) => {
                        self.held = true;
                        self.retarget(true);
                        self.practice_event(PracticeStep::ClickExpand);
                    }
                    (Some(PracticeStep::ClickCollapse), true) => {
                        self.held = false;
                        self.retarget(false);
                        self.practice_event(PracticeStep::ClickCollapse);
                    }
                    _ => {}
                }
            }
            return;
        }
        if self.agent.is_some() && self.selected == agent_island::ID && (agent_island::COLLAPSE..agent_island::OPTION+agent_island::OPTIONS as i32).contains(&id) {
            use agent_island::*;
            match id {
                COLLAPSE => { self.held=false; self.retarget(false); }
                CUSTOM => {
                    if self.agent_view().editing { self.end_agent_edit(true,true); }
                    else if self.agent_view_mut().start_edit() {
                        self.agent_focus_return=GetForegroundWindow();
                        let _=SetForegroundWindow(self.hwnd);
                        let _=SetFocus(Some(self.hwnd));
                        if GetFocus()!=self.hwnd || GetForegroundWindow()!=self.hwnd {
                            self.end_agent_edit(false,false);
                            self.agent_view_mut().feedback="无法取得输入焦点，请在 Codex 中回答";
                        }
                    }
                }
                QUOTA_PREV | QUOTA_NEXT => {
                    self.agent_view_mut().move_quota_page(if id==QUOTA_PREV {-1} else {1});
                    self.compact_key.clear();
                    let _ = self.position();
                }
                PREV | NEXT => {
                    self.end_agent_edit(false,true);
                    if id==PREV {self.agent_view_mut().page=self.agent_view().page.saturating_sub(1);}
                    else if self.agent_view().prompt.as_ref().is_some_and(|p|self.agent_view().page+1<p.questions.len()) {self.agent_view_mut().page+=1;}
                }
                SEND => {
                    if let Some(request)=(!self.session_locked&&!self.island_suppressed()).then(||self.agent_view_mut().submission()).flatten() {
                        if !self.agent.as_ref().is_some_and(|agent| agent.bridge.send(request)) { self.agent_view_mut().feedback="连接已断开，请在 Codex 中回答"; }
                    }
                }
                i if i >= OPTION => { self.end_agent_edit(false,true); self.agent_view_mut().choose((i-OPTION) as usize); }
                _=>{}
            }
            self.dirty=true;
            return;
        }
        if id == 61 {
            if self.alerts.banner.open && self.alerts.active.as_ref().is_some_and(|a| a.hydration.is_some()) {
                match self.record_hydration() {
                    Ok(_) => {
                        let (r, rad) = self.shape();
                        self.alerts.dismiss(r, rad, self.start.elapsed().as_secs_f64(), self.flag("Animation",true));
                    }
                    Err(message) => { self.error = Some(message); }
                }
            }
            self.dirty = true;
            return;
        }
        if id==60{
            let code=self.alerts.active.as_ref().and_then(|a|a.code.clone());
            if let Some(code)=code{
                let result=verification_code::copy(&code,self.hwnd);
                if let Some(a)=self.alerts.active.as_mut(){a.detail=match result{Ok(())=>"验证码已写入剪贴板".into(),Err(e)=>e};}
                self.alerts.banner.hold_until(self.start.elapsed().as_secs_f64()+1.8);
            }else{
                let(r,rad)=self.shape();self.alerts.dismiss(r,rad,self.start.elapsed().as_secs_f64(),self.flag("Animation",true));
            }
            self.dirty=true;return
        }
        match id {
            volume::BUTTON => {if !self.demo {self.volume.refresh(true);} self.dirty=true;},
            volume::RAIL => {},
            50 => match self.updates.phase() {
                "available" => {
                    self.show_settings_page("update");
                    self.pending_center_action = json!({"action":"updateReview"});
                }
                "ready" => {
                    self.updates.ask_apply();
                }
                "downloading" | "switching" | "verifying" => {
                    let _ = self.updates.cancel();
                }
                "completed" => self.close_update(),
                "failed" => {
                    self.request(json!({"version":1,"command":"checkUpdate"}));
                }
                _ => {}
            },
            51 | layout::ACTIVITY_CLOSE => {
                if self.selected == "todos" { self.todo_work.clear_transient(); }
                if let Err(error) = self.delete_activity() {
                    self.error = Some(error.clone());
                    self.show_notice(notifications::Notice{app_id:"LyricIsland.System.Delete".into(),app_name:"点屿".into(),title:"删除失败".into(),body:error,icon:None,source_id:None},true,None,false);
                }
            },
            52 => {
                if self.updates.skip() {
                    self.close_update();
                }
            }
            80 => {
                if self.selected == "todos" && self.a1_panel_shell() { self.todo_open_create(); }
                else {
                    self.show_settings_page("todos");
                    self.pending_center_action = json!({"action":"todoEdit","id":""});
                }
            }
            island_work::TODO_PASTE => self.todo_paste_preview(),
            island_work::TODO_CREATE => self.todo_create_preview(),
            island_work::TODO_EDIT => {
                self.todo_work.clear_transient();
                self.show_settings_page("todos");
                self.pending_center_action = json!({"action":"todoEdit","id":""});
            }
            island_work::TODO_BACK => self.todo_work.clear_transient(),
            island_work::TODO_UNDO => self.todo_undo(),
            island_work::TODO_RETRY => {
                self.todo_work.clear_transient();
                self.show_settings_page("todos");
            }
            1110..=1112 => self.todo_snooze(id),
            island_work::MUSIC_QUEUE_BACK => self.music_queue_back(),
            island_work::MUSIC_QUEUE_OPEN => {
                let source_id = self.music_queue.as_ref().map(|q| q.source_id.clone()).unwrap_or_default();
                if source_id.is_empty() { return; }
                if let Err(error) = activation::open(&source_id) {
                    if let Some(queue) = self.music_queue.as_mut() { queue.message = Some(error); }
                    self.dirty = true;
                }
            }
            81 => {
                if self.plugins.refresh(true) {
                    self.refresh_components();
                    self.dirty = true;
                }
            }
            82 => {
                if self.updates.cancel().is_ok() {
                    self.dirty = true;
                }
            }
            lyric_core::music_layout::MUSIC_CONSOLE_TAB | lyric_core::music_layout::MUSIC_LYRICS_TAB => {
                self.music_console_lyrics = id == lyric_core::music_layout::MUSIC_LYRICS_TAB;
                self.dirty = true;
            }
            resident::FOCUS => {
                let result = self.request(json!({"version":1,"command":"timerCreate",
                    "value":{"mode":"pomodoro","focus":1500,"rest":300,"rounds":4}}));
                if result["success"] != true {
                    self.error = result["message"].as_str().map(str::to_owned);
                }
            }
            resident::TODO => {
                self.show_settings_page("todos");
                self.pending_center_action = json!({"action":"todoEdit","id":""});
            }
            resident::CENTER => self.show_settings(),
            resident::COLLAPSE => {
                self.held = false;
                self.retarget(false);
            }
            20 => self.cycle_component(1),
            21 => self.cycle_component(-1),
            30 => self.active_timer_action("toggle"),
            31 => self.active_timer_action("reset"),
            layout::TIMER_COUNTDOWN_TAB | layout::TIMER_STOPWATCH_TAB => self.show_timer_mode(id == layout::TIMER_STOPWATCH_TAB),
            id if (40..=42).contains(&id) || (1000..1100).contains(&id) || (island_work::TODO_SNOOZE_BASE..1200).contains(&id) => {
                let is_a1 = self.a1_panel_shell();
                let surface = if is_a1 { self.todo_work.surface.clone() } else { island_work::TodoSurface::List };
                let Some(task_id) = self.press_binding.release_todo(id, &surface).filter(|id| !id.is_empty()) else {
                    self.todo_work.feedback = Some(("列表已更新，未执行操作".into(), Instant::now() + Duration::from_secs(3)));
                    return;
                };
                if id >= island_work::TODO_SNOOZE_BASE {
                    // `index` addresses the visible rows in `panel.tasks`; that list drops done
                    // items, so it is only a hit check. Undo compares `todos.items[original_index]`,
                    // so the surface must carry the full-list index instead.
                    let index = (id - island_work::TODO_SNOOZE_BASE) as usize;
                    let hit = self.panel.as_ref().and_then(|p| p.tasks.get(index)).is_some_and(|task| task.id == task_id && task.snooze);
                    let original_index = self.todos.items.iter().position(|task| task.id == task_id);
                    if hit {
                        match original_index {
                            Some(original_index) => {
                                self.todo_work.surface = island_work::TodoSurface::Snooze { id: task_id, original_index };
                                self.todo_work.preview = None;
                            }
                            None => {
                                self.todo_work.feedback = Some(("列表已更新，未执行操作".into(), Instant::now() + Duration::from_secs(3)));
                            }
                        }
                    }
                } else if is_a1 {
                    let current = self.panel.as_ref().and_then(|p| p.tasks.iter().find(|task| task.id == task_id));
                    if current.is_some() { self.todo_complete(&task_id); }
                } else {
                    let Some(task) = self.todos.items.iter().find(|todo| todo.id == task_id && !todo.done(&self.todo_now)).cloned() else {
                        self.todo_work.feedback = Some(("待办已更新，请重新选择".into(), Instant::now() + Duration::from_secs(4)));
                        self.error = Some("待办已更新，请重新选择".into());
                        return;
                    };
                    self.todo_now = todos::Now::local();
                    match self.todos.complete(&task.id, true, &self.todo_now) {
                        Ok(()) => { self.cancel_todo(&task.id); self.refresh_components(); }
                        Err(error) => { self.error = Some(error.clone()); self.todo_work.feedback = Some((format!("完成失败：{error}"), Instant::now() + Duration::from_secs(8))); }
                    }
                }
            }
            11 | 12 => {
                let todo = self.banner_todo.clone();
                if id == 12 && !self.notification_preview {
                    if let Some(n) = self.banner.notice.clone() {
                        self.activate_notice(&n, &todo);
                    }
                }
                let (base, radius) = self.shape();
                self.banner.dismiss(
                    base,
                    radius,
                    self.start.elapsed().as_secs_f64(),
                    self.flag("Animation", true),
                    self.base_needed(),
                );
            }
            0 => {
                if self.expanded {
                    self.held = false;
                    self.retarget(false)
                } else if self.layout.is_taskbar() || self.selected == resident::ID || self.selected == agent_island::ID || self.mini() || self.flag("ClickAnywhereExpand", false) {
                    self.held = true;
                    self.retarget(true)
                }
            }
            1 | 13 => {
                if self.flag("MusicClickOpenApp", false) {
                    if let Err(e) =
                        activation::open(self.snapshot["sourceId"].as_str().unwrap_or(""))
                    {
                        self.error = Some(e);
                    }
                } else if id == 1 {
                    self.held = !self.held;
                    self.retarget(self.held)
                }
            }
            2 => {
                // 手势练习的拖动步骤同样使用原地液体拖拽，不移动窗口。
                let mut cursor = POINT::default();
                let _ = GetCursorPos(&mut cursor);
                self.float_drag_arm = Some((cursor, cursor, RECT::default()));
                self.liquid_dragging = false;
                self.begin_float_drag();
                SetCapture(self.hwnd);
            }
            3 => self.command("previous", 0.),
            4 => {
                if self.demo {
                    self.snapshot["isPlaying"] = json!(self.snapshot["isPlaying"] != true)
                } else {
                    self.command("toggle", 0.)
                }
            }
            5 => self.command("next", 0.),
            14 => {
                self.enable_netease_silent();
            }
            15 => {
                self.seek_confirm = false;
                self.enable_netease_silent();
            }
            6 => {
                // Hidden 译 buttons have no click target at all, so the setting is read here too.
                if self.flag("TranslationButton", true) {
                    // The 译 button is the island's language switch, not a card-only switch.
                    // The collapsed capsule reads its second row from CompactTranslation, so
                    // both move together and the island can never be left in the other language.
                    let translated = !self.flag("Translation", true);
                    self.settings["Translation"] = json!(translated);
                    self.settings["CompactTranslation"] = json!(translated);
                    self.refresh_lyric_translation();
                    let _ = self.save();
                }
            }
            7 => {
                if self.selected == "todos" {
                    self.show_settings_page("todos")
                } else if self.selected.starts_with("timer:") {
                    self.show_settings_page("timers")
                } else {
                    self.show_settings()
                }
            }
            9 => {
                let title = self.snapshot["track"]["title"]
                    .as_str()
                    .unwrap_or("")
                    .to_string();
                let source = self.snapshot["track"]["sourceApp"]
                    .as_str()
                    .unwrap_or("")
                    .to_string();
                std::thread::spawn(move || {
                    shell::favorite(&title, &source, true);
                });
            }
            _ => {}
        }
        self.dirty = true;
    }
    fn update_seek(&mut self, x: f64) {
        let (shape, _) = self.shape();
        let scale = (shape.w / self.layout.card.w).min(shape.h / self.layout.card.h);
        let tx = shape.x + (shape.w - self.layout.card.w * scale) / 2.;
        let g = self.music_geometry();
        if g.track.w <= 0. {
            return;
        }
        self.seek_fraction = ((x - tx - g.track.x * scale) / (g.track.w * scale)).clamp(0., 1.);
        self.dirty = true;
    }
    /// NetEase reports a live timeline but the silent seek channel is not connected.
    fn seek_offer(&self) -> bool {
        !self.demo
            && self.snapshot["track"].is_object()
            && self.snapshot["track"]["songId"]
                .as_str()
                .is_some_and(|s| !s.is_empty())
            && self.snapshot["canSeek"] == false
            && self.snapshot["sourceId"]
                .as_str()
                .is_some_and(|s| s.eq_ignore_ascii_case("cloudmusic.exe"))
    }
    /// Explain automatic connection without changing the running music player.
    fn enable_netease_silent(&mut self) {
        self.seek_confirm = false;
        self.last_poll = Instant::now() - Duration::from_secs(1);
        self.dirty = true;
        if !self.demo {
            std::thread::spawn(|| unsafe {
                let body="正常启动网易云并播放歌曲，点屿会自动连接进度。\r\n\r\n无需脚本、特殊启动参数或重启。后台、最小化和托盘状态均可操作。\r\n\r\n尚未连接时请稍候，并保持两款应用的运行权限一致；未适配的客户端版本继续使用系统媒体会话。".encode_utf16().chain(Some(0)).collect::<Vec<_>>();
                MessageBoxW(
                    None,
                    PCWSTR(body.as_ptr()),
                    windows::core::w!("网易云自动连接状态"),
                    MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND,
                );
            });
        }
    }
    fn progress_value(&self) -> f64 {
        self.progress.fraction(self.start.elapsed().as_secs_f64())
    }
    /// The banner surface as it is being drawn, so a probe can prove the card does not
    /// grow and shrink on its own while a message is on screen.
    fn notification_geometry(&self) -> Value {
        let (r, radius, mix) = self.banner.presentation(self.start.elapsed().as_secs_f64());
        json!({"open":self.banner.open,"x":r.x,"y":r.y,"w":r.w,"h":r.h,"radius":radius,"mix":mix})
    }
    fn music_preview(&self) -> Value {
        let s = self.scene();
        let (background, accent) = self
            .renderer
            .as_ref()
            .map(|r| r.preview_palette())
            .unwrap_or((0x1b1f25, 0xa9e6cd));
        let cover = self.cover_preview.as_deref().filter(|path| path.is_file())
            .and_then(Path::to_str).unwrap_or_default();
        json!({"lyricFrame":self.snapshot["frame"],"lyric":self.snapshot["frame"]["currentLine"],"isPureMusic":self.snapshot["frame"]["isPureMusic"],"secondary":s.secondary,"elapsed":s.elapsed,"duration":s.duration,"progress":s.progress,"highlight":s.highlight,"background":format!("#{background:06X}"),"accent":format!("#{accent:06X}"),"coverPath":cover,"width":s.layout.card.w})
    }
    fn auxiliary_component(&self) -> Option<&str> {
        let index = self.components.iter().position(|c| c == &self.selected)?;
        (self.components.len() > 1).then(|| self.components[(index + 1) % self.components.len()].as_str())
    }
    fn auxiliary_timer_progress(&self) -> Option<(f64, f64)> {
        let id = self.auxiliary_component()?.strip_prefix("timer:")?;
        let timer = self
            .timers
            .items
            .iter()
            .find(|timer| timer.id == id && timer.mode != "stopwatch")?;
        Some((timer.progress(), timer.elapsed_ms as f64))
    }
    fn auxiliary_state(&self) -> (bool, f64) {
        match self.auxiliary_component() {
            Some("update") => (self.updates.active(), 0.),
            Some("music") => (
                self.snapshot["isPlaying"] == true,
                self.start.elapsed().as_secs_f64() * 1000.,
            ),
            Some(id) if id.starts_with("timer:") => self
                .timers
                .items
                .iter()
                .find(|t| id == format!("timer:{}", t.id))
                .map(|t| (t.running, t.elapsed_ms as f64))
                .unwrap_or_default(),
            _ => (false, 0.),
        }
    }
    /// Hands the takeover window the island's own material, geometry and roles before exit.
    fn export_update_appearance(&mut self) {
        self.export_update_appearance_to(self.data.join("Cache/UpdateAppearance"));
    }
    fn export_update_appearance_to(&mut self, directory: PathBuf) {
        let host = self.layout.host;
        let card = self.layout.card;
        let scale = self
            .renderer
            .as_ref()
            .map(|r| (r.dpi as f64 / 96.).clamp(1., 3.))
            .unwrap_or(1.);
        let mut rect = RECT::default();
        let placed = unsafe { GetWindowRect(self.hwnd, &mut rect).is_ok() };
        let (x, y) = if placed {
            (rect.left, rect.top)
        } else {
            (0, 0)
        };
        let width = self
            .renderer
            .as_ref()
            .map(|r| r.width as i32)
            .unwrap_or_else(|| (host.w * scale).ceil().max(1.) as i32);
        let height = self
            .renderer
            .as_ref()
            .map(|r| r.height as i32)
            .unwrap_or_else(|| (host.h * scale).ceil().max(1.) as i32);
        // Export from the live renderer. Creating a second composition swapchain on
        // this HWND both stalled the UI and detached the island's existing visual.
        let Some(mut renderer) = self.renderer.take() else {
            self.error = Some("更新外观导出失败：渲染器未就绪".into());
            return;
        };
        let job = self.updates.job.clone();
        let result = {
            let mut scene = self.scene();
            scene.frame = Frame::expanded();
            scene.layout.host = Rect::new(0., 0., host.w, host.h);
            scene.layout.card = Rect::new(card.x, card.y, card.w, card.h);
            scene.layout_scale = scale;
            scene.notification = None;
            scene.notification_mix = 0.;
            scene.osd = None;
            scene.osd_mix = 0.;
            unsafe {
                renderer.capture_update_appearance(&scene, &directory, (x, y, width, height), &job)
            }
        };
        let live = self.scene();
        let _ = unsafe { renderer.render(&live, true) };
        self.renderer = Some(renderer);
        if let Err(error) = result {
            self.error = Some(format!("更新外观导出失败：{error}"));
        }
    }
    fn opacity_fraction(&self) -> f32 {
        (self.acrylic_preview["IslandOpacity"]
            .as_f64()
            .or_else(|| self.settings["IslandOpacity"].as_f64())
            .unwrap_or(100.)
            .clamp(25., 100.)
            / 100.) as f32
    }
    /// True while the collapsed capsule's overflowed live lyric is marqueing.
    /// The renderer records this during paint, so the loop keeps a frame clock
    /// for the animation even when playback is paused.
    fn lyric_marquee_active(&self) -> bool {
        self.flag("Animation", true)
            && self.opacity > 0.001
            && !self.island_suppressed()
            && self.renderer.as_ref().is_some_and(|r| r.lyric_marquee)
    }
    fn scene(&self) -> Scene<'_> {
        let elapsed = self.progress.seconds(self.start.elapsed().as_secs_f64());
        let duration = self.snapshot["track"]["durationSeconds"]
            .as_f64()
            .unwrap_or(0.);
        let track = &self.snapshot["track"];
        let f = &self.snapshot["frame"];
        let secondary = lyric_presentation::translation(&self.snapshot, self.flag("Translation", true));
        let animate = self.flag("Animation", true);
        let now = Instant::now();
        let frame_time = now.duration_since(self.start).as_secs_f64();
        // Sampled once: two calls per frame meant the bars and their opacity were read at
        // two different instants, so the analyser could disagree with itself mid-fade.
        let activity = self.activity.sample(
            self.start.elapsed().as_secs_f64() * 1000.,
            self.flag("Animation", true),
        );
        let col = |k: &str, default: u32| {
            self.settings[k]
                .as_str()
                .and_then(|s| u32::from_str_radix(s.trim_start_matches('#'), 16).ok())
                .map(|v| 0xff000000 | v)
                .unwrap_or(default)
        };
        let (notice_rect, notice_radius, notice_mix) =
            self.banner.presentation(self.start.elapsed().as_secs_f64());
        let (osd_rect, osd_radius, osd_mix) = self
            .osd_banner
            .presentation(self.start.elapsed().as_secs_f64());
        let (alert_rect,alert_radius,alert_mix)=self.alerts.banner.presentation(self.start.elapsed().as_secs_f64());
        Scene {
            agent: self.agent_view(),
            background_opacity: self.opacity_fraction(),
            alert: self.alerts.active.as_ref().filter(|_|self.alerts.visible()),
            alert_rect, alert_radius, alert_mix,
            glow: self.glow.frame(
                self.start.elapsed().as_secs_f64() * 1000.,
                self.flag("Animation", true),
            ),
            transient_only: (self.banner.visible() || self.osd_banner.visible() || self.alerts.visible())
                && !self.base_needed(),
            custom_geometry: if self.music_custom.enabled || self.custom_from.is_some() {
                Some(self.music_geometry())
            } else {
                None
            },
            previous_context: f["previousLine"].as_str().unwrap_or(""),
            next_context: f["nextLine"].as_str().unwrap_or(""),
            controls_opacity: if self.music_custom.enabled {
                1.
            } else {
                let ml = layout::MusicLayout::from_setting(
                    self.settings["MusicExpandedLayout"]
                        .as_str()
                        .unwrap_or("SideBySide"),
                );
                1. - lyric_core::music_layout::immersion_amount(ml, self.music_mix, self.music_custom.enabled)
                    * (1. - self.music_controls.value.clamp(0., 1.))
            },
            play_shape: self.play_shape.value.clamp(0., 1.),
            capsule_radius: if self.layout.is_taskbar() {
                // A3 Pill design radius is 10 DIP (Transparent has no shell).
                10.0
            } else {
                lyric_core::island_layout::capsule_shell_radius(
                    self.settings["CapsuleCornerRadius"].as_f64(),
                    self.layout.capsule.h,
                )
            },
            taskbar_transparent: self.settings["TaskbarStyle"].as_str().unwrap_or("Transparent") != "Pill",
            taskbar_light: self.taskbar_light,
            taskbar_hovered: self.cursor_inside || self.pressed > 0,
            cursor_pos: self.cursor_pos,
            update_phase: self.updates.phase(),
            feedback: self.feedback.map(|v| v.value.clamp(0., 0.16) as f32),
            dynamic_source: self.settings["IslandColorSource"]
                .as_str()
                .unwrap_or("Content"),
            dynamic_system_seed: theme_accent::system_accent(),
            dynamic_custom_seed: self.settings["IslandDynamicSeedColor"]
                .as_str()
                .and_then(|s| u32::from_str_radix(s.trim_start_matches('#'), 16).ok())
                .unwrap_or(0xb1e8d1),
            dynamic_high_contrast: self.flag("DynamicColorHighContrast", false),
            font_family: self.settings["IslandFontFamilyRender"]
                .as_str()
                .unwrap_or("Noto Sans SC"),
            timer_mono: self.flag("TimerMonoDigits", false),
            hidden_edge: self.hidden_edge(),
            morph: self
                .island_morph
                .presentation(frame_time, self.layout.host),
            expressive_dark: true,
            mini: self.mini(),
            mini_light_field: self.settings["MiniMaterial"] == "LightField",
            classic_capsule: crate::renderer::Material::from_setting(
                self.settings["ClassicCapsuleMaterial"]
                    .as_str()
                    .unwrap_or("SmokedCrystal"),
            ),
            mini_capsule: crate::renderer::Material::from_setting(
                self.settings["MiniMaterial"].as_str().unwrap_or("SmokedCrystal"),
            ),
            mini_ink: 0xfff4f6f8,
            mini_outline: 0xe0000000,
            translation_button: self.flag("TranslationButton", true),
            translation_enabled: self.flag("Translation", true),
            translation_tooltip: self.tooltip_visible,
            volume_level: self.volume.level,
            volume_muted: self.volume.muted,
            audio_device: self.volume.device_name.as_deref(),
            music_source: track["sourceApp"].as_str().unwrap_or(""),
            music_console_lyrics: self.music_console_lyrics,
            source_badge: track["sourceApp"]
                .as_str()
                .is_some_and(|source| source.eq_ignore_ascii_case("Netease")),
            music_source_icon: self.music_source_icon.as_ref(),
            tool_theme: theme_accent::resolve(&self.settings),
            material: crate::renderer::Material::expanded(&self.settings, self.mini()),
            popup_material: crate::renderer::Material::from_setting(
                self.settings["PopupMaterial"].as_str().unwrap_or("SmokedCrystal"),
            ),
            drag_panel: self.drag_panel.as_ref(),
            drag_active: self.swipe.is_some_and(|s| s.active),
            drag_scale_x: self.drag_scale_x.value,
            drag_scale_y: self.drag_scale_y.value,
            drag_render_x: self.drag_offset_x.value,
            drag_render_y: self.drag_offset_y.value,
            switch_outgoing: self.slide_outgoing,
            switch_direction: self.slide_direction,
            auxiliary_timer: self.auxiliary_timer_progress(),
            auxiliary_running: self.auxiliary_state().0,
            auxiliary_elapsed: self.auxiliary_state().1,
            auxiliary_update_progress: self.updates.panel().progress,
            auxiliary_update_completed: matches!(self.updates.phase(), "ready" | "completed"),
            auxiliary_kind: match self.auxiliary_component() {
                Some(agent_island::ID) => agent_island::KIND,
                Some("todos") => 2,
                Some("update") => 3,
                Some(id) if id.starts_with("timer:") => 1,
                _ => 0,
            },
            panel: self.panel.as_ref(),
            previous_panel: self.previous_panel.as_ref(),
            resident: &self.resident.view,
            component_count: if self.separated_satellite() { self.components.len() } else { 1 },
            switching: self.switching,
            switch_offset: self.slide.value,
            preset_enter: self.music_start.map_or(1., |start|
                lyric_core::music_layout::music_layout_mix(0., 1., start.elapsed().as_secs_f64())),
            swipe_offset: self.swipe_offset(),
            todo_scroll: self.todo_scroll,
            todo_work: &self.todo_work,
            todos: &self.todos.items,
            music_queue: self.music_queue.as_ref().unwrap_or(&self.music_queue_default),
            music_queue_open: self.music_queue.is_some(),
            lyric_cover_color: self.flag("LyricColorFromCover", true),
            cover_background: self.flag("CoverBackground", false),
            expanded_cover_background: self.flag("ExpandedMonetEnabled", true),
            cover_overlay: self.flag("ExpandedCoverOverlay", true),
            acrylic_card_frost: self.acrylic_preview["AcrylicCardFrost"]
                .as_f64()
                .or_else(|| self.settings["AcrylicCardFrost"].as_f64())
                .unwrap_or(40.),
            acrylic_card_opacity: self.acrylic_preview["AcrylicCardOpacity"]
                .as_f64()
                .or_else(|| self.settings["AcrylicCardOpacity"].as_f64())
                .unwrap_or(60.),
            acrylic_capsule_frost: self.acrylic_preview["AcrylicCapsuleFrost"]
                .as_f64()
                .or_else(|| self.settings["AcrylicCapsuleFrost"].as_f64())
                .unwrap_or(40.),
            acrylic_capsule_opacity: self.acrylic_preview["AcrylicCapsuleOpacity"]
                .as_f64()
                .or_else(|| self.settings["AcrylicCapsuleOpacity"].as_f64())
                .unwrap_or(0.),
            demo: self.demo,
            animate: self.flag("Animation", true),
            notification: self.banner.notice.as_ref(),
            notification_rect: notice_rect,
            notification_radius: notice_radius,
            notification_mix: notice_mix,
            osd: if self.banner.visible() {
                None
            } else {
                self.osd_banner.notice.as_ref()
            },
            osd_rect,
            osd_radius,
            osd_mix,
            layout: self.layout,
            frame: self.frame,
            radius: self.options().radius,
            resizing: self.transition.is_some(),
            time_ms: frame_time * 1000.,
            lyric: &self.lyric,
            previous_lyric: &self.previous_lyric,
            compact_secondary: &self.compact_secondary,
            compact_translation: self.compact_translation_motion.sample(&self.compact_secondary, now, animate),
            card_translation: self.card_translation_motion.sample(secondary, now, animate),
            has_lyric: f["currentLine"].as_str().is_some_and(|line| !line.trim().is_empty()),
            lyric_age_ms: if self.flag("Animation", true) {
                self.lyric_start.elapsed().as_secs_f64() * 1000.
            } else {
                1000.
            },
            secondary,
            title: track["title"].as_str().unwrap_or("暂无播放"),
            artist: track["artist"]
                .as_str()
                .unwrap_or("打开播放器，开始一首音乐"),
            playing: self.snapshot["isPlaying"] == true,
            seek_offer: self.seek_offer(),
            seek_confirm: self.seek_confirm,
            highlight: if self.flag("WordHighlight", true) {
                if self.flag("Animation", true) {
                    self.lyric_fill.sample(&self.snapshot, Instant::now())
                } else {
                    lyric_presentation::progress(&self.snapshot)
                }
            } else {
                0.
            },
            progress: if self.seeking {
                self.seek_fraction
            } else {
                self.progress_value()
            },
            elapsed: if self.seeking {
                self.seek_fraction * duration
            } else {
                elapsed
            },
            duration,
            font_size: self.settings["FontSize"].as_f64().unwrap_or(12.5),
            music_layout: layout::MusicLayout::from_setting(
                self.settings["MusicExpandedLayout"].as_str().unwrap_or("SideBySide"),
            ),
            music_mix: self.music_mix,
            text_color: col("ExpandedTextColor", 0xffffffff),
            component_color: col("ExpandedComponentColor", 0xffffffff),
            progress_color: col("LyricProgressColor", 0xffddf6ff),
            progress_bar: dotisle_render::progress::BarStyle::from_setting(
                self.settings["ProgressBarStyle"].as_str().unwrap_or("Normal"),
            ),
            progress_thumb: if self.flag("ProgressBarThumbEnabled", false) {
                dotisle_render::progress::ThumbStyle::from_setting(
                    self.settings["ProgressBarThumb"].as_str().unwrap_or("Pill"),
                )
            } else {
                dotisle_render::progress::ThumbStyle::None
            },
            progress_thumb_spin: self.flag("ProgressBarThumbSpin", false),
            progress_glow: self.flag("ProgressBarGlow", true),
            lyric_glow: self.flag("MusicLyricGlow", true),
            transport_theme: dotisle_render::transport::TransportTheme::from_setting(
                self.settings["TransportTheme"].as_str().unwrap_or("Layered"),
            ),
            hover: self.hover,
            pressed: self.pressed,
            opacity: self.opacity as f32,
            transparent: self.transparent,
            floating: !self.mini() && self.flag("Floating", false),
            a1_music: self.a1_music(),
            practice_move: self.practice_step() == Some(PracticeStep::Move),
            favorite_enabled: track["sourceApp"]
                .as_str()
                .is_some_and(|s| s.eq_ignore_ascii_case("Netease")),
            has_track: track.is_object(),
            layout_scale: unsafe { GetDpiForWindow(self.hwnd).max(96) as f64 / 96. },
            activity_scales: activity.0,
            activity_opacity: activity.1,
            cover_opacity: 1.,
            cover_age_ms: self.cover_start.elapsed().as_secs_f64() * 1000.,
            track_age_ms: self.track_start.elapsed().as_secs_f64() * 1000.,
            outgoing_opacity: self.outgoing_opacity,
            outgoing_y: self.outgoing_y,
        }
    }
    unsafe fn island_preview(&mut self, value: &Value) -> std::result::Result<Value, String> {
        let mode = value["mode"].as_u64().unwrap_or(0).min(2);
        if self.fullscreen_suppressed { return Err("全屏应用正在隐藏灵动岛".into()); }
        if !self.snapshot["track"].is_object() && self.panel.is_none() {
            return Err("当前没有可预览的灵动岛内容".into());
        }
        self.ensure_renderer().map_err(|error| error.to_string())?;
        let mut renderer = self.renderer.take().ok_or("原生预览渲染器不可用")?;
        let result = (|| -> std::result::Result<Value, String> {
            let mut scene = self.scene();
            if !scene.layout.is_taskbar() {
                let mini = value["mini"].as_bool().unwrap_or(scene.mini);
                if mini != scene.mini {
                    scene.layout.set_compact(self.compact_base(), compact::collapsed_height(mini));
                    scene.mini = mini;
                    scene.material = crate::renderer::Material::expanded(&self.settings, mini);
                }
                let gap = value["gap"].as_f64().unwrap_or(0.).clamp(0., 24.);
                scene.layout.card.y += gap;
                scene.layout.capsule.y += gap;
                if mode != 2 { scene.layout.host.h = scene.layout.capsule.y + scene.layout.capsule.h + 34.; }
            }
            if mode == 1 && (scene.mini || self.components.len() < 2 || !value["dual"].as_bool().unwrap_or(self.separated_satellite())) {
                return Err("当前没有同时活动的卫星岛".into());
            }
            scene.component_count = if mode == 1 { self.components.len() } else { 1 };
            scene.frame = if mode == 2 { Frame::expanded() } else { Frame::hidden(self.options()) };
            scene.radius = value["radius"].as_f64().unwrap_or(scene.radius).clamp(8., 48.);
            scene.opacity = 1.;
            scene.controls_opacity = 1.;
            scene.notification = None;
            scene.osd = None;
            scene.alert = None;
            scene.hidden_edge = false;
            scene.morph = Default::default();
            scene.transient_only = false;
            scene.switching = false;
            scene.drag_active = false;
            scene.switch_offset = 0.;
            scene.swipe_offset = 0.;
            scene.hover = 0;
            scene.pressed = 0;
            scene.lyric_age_ms = 1000.;
            let png = renderer.capture_layout_frame(&scene).map_err(|error| error.to_string())?;
            Ok(json!({"success":true,"width":scene.layout.host.w,"height":scene.layout.host.h,"padding":0,
                "png":base64::engine::general_purpose::STANDARD.encode(png)}))
        })();
        self.renderer = Some(renderer);
        result
    }
    unsafe fn music_layout_preview(&mut self, value: &Value) -> std::result::Result<Value, String> {
        use lyric_core::custom_layout::{element_label, elements, resizable, Layout};

        let draft = Layout::from_value(value)?;
        self.ensure_renderer().map_err(|error| error.to_string())?;
        let mut renderer = self.renderer.take().unwrap();
        let result = (|| -> std::result::Result<Value, String> {
            let mut s = self.scene();
            s.music_mix = s.music_layout.position();
            let width = s.layout.card.w;
            if draft.enabled || draft == Layout::default() {
                s.transport_theme = dotisle_render::transport::TransportTheme::from_setting(&draft.transport_theme);
                s.progress_bar = dotisle_render::progress::BarStyle::from_setting(&draft.bar_style);
                s.progress_thumb = if draft.thumb_enabled {
                    dotisle_render::progress::ThumbStyle::from_setting(&draft.thumb_style)
                } else {
                    dotisle_render::progress::ThumbStyle::None
                };
                s.progress_thumb_spin = draft.thumb_spin;
            }
            let geometry = if draft.enabled {
                let geometry = draft.geometry(width, s.layout_scale, s.font_size, s.music_mix);
                s.custom_geometry = Some(geometry);
                geometry
            } else {
                s.custom_geometry = None;
                lyric_core::music_layout::expanded_music_geometry(width, s.music_layout, s.music_mix, s.layout_scale, s.font_size, s.music_console_lyrics)
            };
            // Render the settled expanded music scene, without presenting a second island.
            let pad = 20.;
            let height = lyric_core::island_layout::CARD_HEIGHT;
            s.layout.card = Rect::new(pad, pad, width, height);
            s.layout.host = Rect::new(0., 0., width + 2. * pad, height + 2. * pad);
            s.frame = Frame::expanded();
            s.opacity = 1.;
            s.controls_opacity = 1.;
            s.component_count = 1;
            s.panel = None;
            s.notification = None;
            s.osd = None;
            s.alert = None;
            s.transient_only = false;
            s.drag_active = false;
            s.switching = false;
            s.switch_offset = 0.;
            s.swipe_offset = 0.;
            s.resizing = false;
            s.hover = 0;
            s.pressed = 0;
            s.feedback = [0.; 64];
            s.translation_tooltip = false;
            s.seek_offer = false;
            s.lyric_age_ms = 1000.;
            s.cover_age_ms = 1000.;
            s.track_age_ms = 1000.;
            let png = renderer.capture_layout_frame(&s).map_err(|error| error.to_string())?;
            let hitboxes = elements(&geometry).into_iter().map(|(id, rect)| {
                json!({"id":id,"label":element_label(id),"resizable":resizable(id),
                    "x":rect.x,"y":rect.y,"w":rect.w,"h":rect.h})
            }).collect::<Vec<_>>();
            Ok(json!({"success":true,"width":width,"height":height,"padding":pad,
                "elements":hitboxes,"hasTrack":s.has_track,
                "png":base64::engine::general_purpose::STANDARD.encode(png)}))
        })();
        self.renderer = Some(renderer);
        result
    }
    unsafe fn draw(&mut self) -> Result<()> {
        if self.hidden_edge() || self.hidden_mini_mode() || self.island_morph.active() {
            self.opacity = 1.;
            self.display_wanted = true;
        }
        // Take the renderer to split immutable scene data from mutable graphics state.
        if self.island_suppressed() {
            self.dirty = false;
            return Ok(());
        }
        let showing = self.opacity > 0.001;
        // A fully transparent swapchain can leave DWM presenting the last visible
        // frame (a pale ghost of the capsule). Hide the visual window instead of
        // trusting the compositor to discard it.
        if !showing {
            if IsWindowVisible(self.visual_hwnd).as_bool() {
                let _ = ShowWindow(self.visual_hwnd, SW_HIDE);
            }
            self.sync_input_region()?;
            self.dirty = false;
            return Ok(());
        }
        // A moving topmost overlay competes with video for GPU and compositor
        // time. Preserve the opt-in visible island with a bounded present rate.
        if self.foreground_fullscreen
            && self.continuous_last.elapsed() < Duration::from_millis(125)
            && IsWindowVisible(self.visual_hwnd).as_bool()
        {
            return Ok(());
        }
        self.ensure_renderer()?;
        if let Some(mut r) = self.renderer.take() {
            let scene = self.scene();
            let frame_time = scene.time_ms / 1000.;
            let result = r.render(&scene, true);
            self.renderer = Some(r);
            if !result? {
                self.dirty = true;
                return Ok(());
            }
            self.sync_input_region_at(frame_time)?;
            self.render_frames += 1;
            if self.render_frames == 1 {
                if let Some(dir) = std::env::var_os("DOTISLE_PROFILE_DIR") {
                    let dir = std::path::PathBuf::from(dir);
                    let _ = std::fs::create_dir_all(&dir);
                    let _=std::fs::write(dir.join("native-first-frame.json"),json!({"firstAppFrameMs":self.start.elapsed().as_secs_f64()*1000.,"unixMs":std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap_or_default().as_millis()}).to_string());
                }
            }
        }
        if !IsWindowVisible(self.visual_hwnd).as_bool() {
            let _ = ShowWindow(self.visual_hwnd, SW_SHOWNA);
            if self.taskbar_mode() {
                let _ = window_level::apply(self.visual_hwnd, self.hwnd, true, false);
            }
        }
        self.continuous_last = Instant::now();
        self.dirty = false;
        Ok(())
    }
    /// Build the GPU renderer on demand: a hidden or idle island pays nothing for
    /// a GPU context it is not painting with. The
    /// first visible frame after a long idle period pays the creation cost instead.
    unsafe fn ensure_renderer(&mut self) -> Result<()> {
        if self.renderer.is_some() {
            return Ok(());
        }
        let dpi = GetDpiForWindow(self.hwnd).max(96) as f32;
        let scale = dpi as f64 / 96.;
        let width = (self.layout.host.w * scale).ceil() as u32;
        let height = (self.layout.host.h * scale).ceil() as u32;
        let font = self.base.join("Assets/Fonts/NotoSansSC.ttf");
        self.renderer = Some(Renderer::new(self.visual_hwnd, width, height, dpi, &font)?);
        if let Some(prepared) = self.pending_cover.take() {
            if let Some(r) = &mut self.renderer {
                r.apply_cover(prepared);
            }
        }
        self.renderer_generation += 1;
        self.cover_version = u64::MAX;
        self.last_poll = Instant::now() - Duration::from_secs(1);
        Ok(())
    }
    fn activate_notice(&mut self, notice: &notifications::Notice, todo: &Option<String>) {
        if todo.as_ref().is_some_and(|id| id.starts_with("device:")) {
        } else if todo.as_ref().is_some_and(|id| id.starts_with("timer:")) {
            self.show_settings_page("timers");
        } else if todo.as_ref().is_some_and(|id| id.starts_with("focus:")) {
            self.show_settings_page("timers");
        } else if todo.as_ref().is_some_and(|id| id.starts_with("rule:")) {
            self.show_settings_page("notifications");
        } else if todo.is_some() {
            self.show_settings_page("todos");
        } else if self.flag("NotificationClickOpenApp", true) {
            if let Err(e) = activation::open(&notice.app_id) {
                self.error = Some(e);
            }
        }
    }
    fn show_notice(
        &mut self,
        notice: notifications::Notice,
        preview: bool,
        todo: Option<String>,
        chime: bool,
    ) {
        if !preview && todo.is_none() {
            let policy = notifications::Policy::from_settings(&self.settings);
            if !policy.should_show() || !policy.permits(&notice.app_id, &notice.app_name) {
                return;
            }
        }
        if self.fullscreen_suppressed { return; }
        if self.practice.is_some() {
            if !preview { self.enqueue(Queued{notice,todo,chime}); }
            return;
        }
        let device = notice.app_id.starts_with("LyricIsland.Device");
        // 任务栏模式下通知依然照常在屏幕正上方独立弹窗展示，绝不从底部任务栏冒出
        if self.flag("TaskbarModeEnabled", false) {
            self.notification_preview = preview;
            let font = self.base.join("Assets/Fonts/NotoSansSC.ttf");
            let animate = self.flag("Animation", true);
            let theme = self.hint_theme();
            let monitor = self.target_monitor();
            if let Err(e) = unsafe {
                self.top_popup
                    .show_notice(notice, todo.clone(), monitor, &font, animate, theme)
            } {
                self.error = Some(e.to_string());
            }
            if !preview && chime {
                if let Err(e) = if device {
                    sound::play_device(&self.settings, false)
                } else {
                    sound::play(&self.settings, todo.is_some(), false)
                } {
                    self.error = Some(e);
                }
            }
            return;
        }
        if self.alerts.visible(){
            if preview{self.alerts=Default::default();}
            else{self.enqueue(Queued{notice,todo,chime});return;}
        }
        if !preview && !self.wake_for_transient_notice() {
            return;
        }
        // The banner height below is measured once, so the renderer must exist here
        // even when the island was fully retired a moment ago.
        unsafe {
            let _ = self.ensure_renderer();
        }
        self.notification_preview = preview;
        self.banner_todo = todo.clone();
        let now = self.start.elapsed().as_secs_f64();
        if self.osd_banner.visible() {
            let (r, rad) = self.shape();
            self.osd_banner
                .dismiss(r, rad, now, false, self.base_needed());
        }
        let (base, radius) = self.shape();
        if let Some(r) = &mut self.renderer {
            r.set_notice_images(&notice);
        }
        let width = banner::NOTICE_WIDTH.min(self.layout.host.w - 48.);
        let height = self
            .renderer
            .as_mut()
            .and_then(|r| unsafe { r.notification_height(&notice, width) }.ok())
            .unwrap_or(80.);
        self.banner.show(
            notice,
            base,
            radius,
            self.layout.host.w,
            height,
            now,
            self.flag("Animation", true),
        );
        // The chime is bound to a banner actually appearing. Previews, paused
        // notifications, whitelist rejects and repeats never reach this point.
        if !preview && chime {
            if let Err(e) = if device {
                sound::play_device(&self.settings, false)
            } else {
                sound::play(&self.settings, todo.is_some(), false)
            } {
                self.error = Some(e);
            }
        }
        self.hide_at = None;
        self.fade(1.);
        self.dirty = true;
    }
    /// System hints share the island surface but never the notification queue: they are
    /// ephemeral, so a newer state replaces the previous one instead of stacking.
    fn hint_theme(&self) -> renderer::MaterialTheme {
        let material = renderer::Material::from_setting(
            self.settings["PopupMaterial"].as_str().unwrap_or("SmokedCrystal"),
        );
        let cover = self.flag("ExpandedMonetEnabled", true);
        let mut theme = self
            .renderer
            .as_ref()
            .map(|r| r.material_theme(material, cover))
            .unwrap_or_else(|| renderer::MaterialTheme::new(material, cover));
        // Popup hosts must paint the real accessibility state; the island scene
        // gets the same value through Scene::dynamic_high_contrast.
        theme.high_contrast = self.flag("DynamicColorHighContrast", false);
        theme
    }
    fn sync_bottom_material(&mut self) {
        if self.bottom_osd.visible() {
            let theme = self.hint_theme();
            if let Err(e) = unsafe { self.bottom_osd.set_theme(theme) } {
                self.error = Some(e.to_string());
            }
        }
        if self.top_popup.visible() {
            let theme = self.hint_theme();
            if let Err(e) = unsafe { self.top_popup.set_theme(theme) } {
                self.error = Some(e.to_string());
            }
        }
    }
    fn show_osd(&mut self, hint: osd::Hint, preview: bool) {
        if self.fullscreen_suppressed { return; }
        if !preview
            && (!self.flag("SystemStateHintsEnabled", true)
                || self.flag("PauseNotifications", false))
        {
            return;
        }
        if self.demo && !preview {
            return;
        }
        if self.settings["SystemStateHintPlacement"].as_str() == Some("Bottom") {
            let font = self.base.join("Assets/Fonts/NotoSansSC.ttf");
            let animate = self.flag("Animation", true);
            let theme = self.hint_theme();
            if let Err(e) = unsafe {
                self.bottom_osd
                    .show(hint.notice(), self.hwnd, &font, animate, theme)
            } {
                self.error = Some(e.to_string());
            }
            return;
        }
        if self.flag("TaskbarModeEnabled", false) {
            if !preview && (self.top_popup.notice_visible() || self.top_popup.alert_visible()) {
                return;
            }
            let font = self.base.join("Assets/Fonts/NotoSansSC.ttf");
            let animate = self.flag("Animation", true);
            let theme = self.hint_theme();
            let monitor = self.target_monitor();
            if let Err(e) = unsafe {
                self.top_popup
                    .show_osd(hint.notice(), monitor, &font, animate, theme)
            } {
                self.error = Some(e.to_string());
            }
            return;
        }
        if self.practice.is_some() || (self.user_hidden && !preview) {
            return;
        }
        let now = self.start.elapsed().as_secs_f64();
        // A message the user is reading always wins; the hint is transient and is dropped
        // instead of cutting the notification short.
        if self.banner.visible() || self.alerts.visible() {
            if !preview {
                return;
            }
            let (r, rad) = self.shape();
            self.banner.dismiss(r, rad, now, false, self.base_needed());
        }
        let (base, radius) = self.shape();
        self.osd_banner.show_compact(
            hint.notice(),
            base,
            radius,
            self.layout.host.w,
            now,
            self.flag("Animation", true),
        );
        self.hide_at = None;
        self.fade(1.);
        self.dirty = true;
    }
    fn flush_osd(&mut self) {
        if !self.flag("SystemStateHintsEnabled", true) {
            self.pending_osd = 0;
            return;
        }
        let pending = std::mem::take(&mut self.pending_osd);
        if pending == 0 {
            return;
        }
        for hint in self.osd.flush(pending, true, true, true) {
            self.show_osd(hint, false);
        }
    }
    fn apply_osd(&mut self) {
        if self.demo {
            return;
        }
        if self.flag("SystemStateHintsEnabled", true) && !self.fullscreen_suppressed {
            unsafe {
                self.osd.install(self.hwnd);
            }
        } else {
            self.osd.uninstall();
            self.pending_osd = 0;
            unsafe {
                self.bottom_osd.clear();
            self.top_popup.clear();
            }
            if self.osd_banner.visible() {
                let now = self.start.elapsed().as_secs_f64();
                let (r, rad) = self.shape();
                self.osd_banner
                    .dismiss(r, rad, now, false, self.base_needed());
            }
        }
    }
    // Settle the old state before any clock mutation. The message queue runs
    // before tick(), so applying its whole gap after resume/next would charge
    // paused time to the new phase (or time before creation to a new timer).
    fn advance_timers(&mut self, now: Instant) {
        let dt = now.saturating_duration_since(self.last_timer);
        self.last_timer = now;
        if !self.timers.items.iter().any(|t| t.running && !t.finished) {
            self.timer_fraction = 0;
            return;
        }
        let nanos = dt.as_nanos() + self.timer_fraction;
        self.timer_fraction = nanos % 1_000_000;
        let elapsed_ms = (nanos / 1_000_000).min(u64::MAX as u128) as u64;
        if elapsed_ms == 0 { return; }
        if self.timers.items.iter().any(|t| t.running && !t.finished &&
            (t.mode == "workflow" || (t.mode == "pomodoro" && t.phase == "focus"))) {
            self.shared_widget_data.advance_focus(&self.timers.items, elapsed_ms);
        }
        let events = self.timers.advance(elapsed_ms);
        if !events.is_empty() {
            for t in events {
                let notice = notifications::Notice {
                    app_id: "LyricIsland.Timer".into(),
                    app_name: "计时器".into(),
                    title: t.name.clone(),
                    body: if t.finished {
                        "计时已完成".into()
                    } else {
                        t.subtitle()
                    },
                    icon: None,
                    source_id: None,
                };
                self.enqueue(Queued {
                    notice: notice.clone(),
                    todo: Some(format!("timer:{}", t.id)),
                    chime: true,
                });
                self.record_history("timer", &notice, None);
            }
            if let Err(e) = self.timers.persist() {
                self.error = Some(e);
            }
        }
    }
    fn record_hydration(&mut self) -> std::result::Result<reminder_plugins::Hydration, String> {
        let date = todos::Now::local().date;
        let next = self.reminder_plugins.hydration(&self.settings["HydrationToday"], &date).log(&date)?;
        let before = std::mem::replace(&mut self.settings["HydrationToday"], next);
        if let Err(error) = self.save() {
            self.settings["HydrationToday"] = before;
            return Err(error);
        }
        let progress = self.reminder_plugins.hydration(&self.settings["HydrationToday"], &date);
        if let Some(alert) = self.alerts.active.as_mut().filter(|a| a.hydration.is_some()) {
            alert.hydration = Some(progress);
            self.dirty = true;
        }
        if progress.drank_ml >= progress.goal_ml {
            self.alerts.remove_pending(reminder_plugins::Kind::Water.alert_key());
        }
        Ok(progress)
    }
    fn cancel_extension_alerts(&mut self, prefix: &str) {
        self.dirty |= self.alerts.cancel_prefix(prefix);
        self.top_popup.cancel_alert_prefix(prefix);
    }
    fn save_reminder_plugin(&mut self, kind: reminder_plugins::Kind, next: Value) -> Value {
        let old = std::mem::replace(&mut self.settings["ReminderPlugins"], next.clone());
        if let Err(message) = self.save() {
            self.settings["ReminderPlugins"] = old;
            return json!({"success":false,"message":message});
        }
        if self.reminder_plugins.apply(kind, &next) {
            if next[kind.id()]["enabled"] == false {
                self.cancel_extension_alerts(kind.alert_key());
                return json!({"success":true,"reminderPlugins":next,"message":"已保存"});
            }
            self.alerts.remove_pending(kind.alert_key());
            if self.alerts.active.as_ref().is_some_and(|a| a.key == kind.alert_key()) {
                let (r,rad) = self.shape();
                self.alerts.dismiss(r,rad,self.start.elapsed().as_secs_f64(),self.flag("Animation",true));
                self.dirty = true;
            }
        }
        json!({"success":true,"reminderPlugins":next,"message":"已保存"})
    }
    fn tick_reminder_plugins(&mut self, sample: screen_time::Sample, foreground_protected: bool) {
        if !self.reminder_plugins.enabled() { return; }
        let can_show = !foreground_protected && !self.session_locked && self.practice.is_none() && !self.island_suppressed() && !self.flag("PauseNotifications", false);
        let due = self.reminder_plugins.sample(sample.active_ms, sample.continuous, can_show);
        for kind in reminder_plugins::Kind::ALL {
            if !due[kind as usize] { continue; }
            let mut alert = capsule_alert::Alert::wellness(kind);
            if kind == reminder_plugins::Kind::Water {
                let progress = self.reminder_plugins.hydration(&self.settings["HydrationToday"], &todos::Now::local().date);
                if progress.drank_ml >= progress.goal_ml { continue; }
                alert = alert.with_hydration(progress);
            }
            if !self.wake_for_transient_notice() { continue; }
            self.alerts.enqueue(alert);
        }
    }
    fn suppress_wellness_interrupt(&mut self) {
        self.dirty |= self.alerts.cancel_wellness();
        self.finish_transient();
    }
    unsafe fn hide_island_windows(&mut self) {
        let _ = ShowWindow(self.hwnd, SW_HIDE);
        let _ = ShowWindow(self.visual_hwnd, SW_HIDE);
    }
    unsafe fn poll_island_visibility(&mut self, force: bool) -> Result<()> {
        let docked = self.taskbar_mode() && !self.demo;
        let hide_in_fullscreen = !self.demo && self.flag("HideIslandWhenFullscreen", true);
        let was_suppressed = self.island_suppressed();
        if self.demo && !was_suppressed { return Ok(()); }
        if !force && self.last_island_visibility_check.elapsed() < Duration::from_millis(200) { return Ok(()); }
        self.last_island_visibility_check = Instant::now();
        let monitor = self.target_monitor();
        let was_fullscreen = self.fullscreen_suppressed;
        let was_foreground_fullscreen = self.foreground_fullscreen;
        self.foreground_fullscreen = !self.demo && taskbar::foreground_fullscreen_on(monitor);
        self.fullscreen_suppressed = hide_in_fullscreen && self.foreground_fullscreen;
        if was_foreground_fullscreen != self.foreground_fullscreen {
            if let Some(backend) = &self.backend { backend.set_fullscreen(self.foreground_fullscreen); }
            if let Some(wake) = &self.settings_wake { wake.signal(); }
        }
        if was_fullscreen != self.fullscreen_suppressed {
            self.apply_osd();
            if self.fullscreen_suppressed {
                self.banner = Default::default();
                self.banner_todo = None;
                self.osd_banner = Default::default();
            }
        }
        if (was_foreground_fullscreen && !self.foreground_fullscreen)
            || (was_fullscreen && !self.fullscreen_suppressed)
        {
            self.last_poll = Instant::now() - Duration::from_secs(1);
            self.dirty = true;
        }
        let check_taskbar = docked && !self.fullscreen_suppressed;
        let probe = if check_taskbar { taskbar::probe_for_monitor(monitor) } else { None };
        self.taskbar_suppressed = check_taskbar && taskbar::should_suppress(monitor, probe, self.hwnd, self.visual_hwnd);
        if self.island_suppressed() {
            if !was_suppressed {
                self.hide_island_windows();
                let (shape, radius) = self.shape();
                self.alerts.clear(shape, radius, self.start.elapsed().as_secs_f64(), false);
                self.finish_transient();
            }
            if !was_suppressed || (self.fullscreen_suppressed && !was_fullscreen) {
                self.top_popup.clear();
            }
            return Ok(());
        }
        if was_suppressed {
            self.position_on(monitor)?;
            // Restore the input window without activating it or changing manual visibility.
            let _ = ShowWindow(self.hwnd, SW_SHOWNA);
            self.dirty = true;
        }
        if !docked { return Ok(()); }
        if probe != self.last_taskbar_probe { self.position()?; }
        let light = taskbar::is_system_light_taskbar();
        if light != self.taskbar_light { self.taskbar_light = light; self.dirty = true; }
        if self.opacity > 0.001 && probe.is_some_and(|p| taskbar::is_behind_taskbar(self.visual_hwnd, p.hwnd)
            || taskbar::is_behind_taskbar(self.hwnd, p.hwnd)) {
            window_level::apply(self.visual_hwnd, self.hwnd, true, false)?;
        }
        Ok(())
    }
    unsafe fn end_agent_edit(&mut self, save: bool, restore: bool) {
        if let Some(agent) = &mut self.agent { agent.view.finish_edit(save); }
        let prev=std::mem::take(&mut self.agent_focus_return);
        unsafe {
            if restore && !prev.0.is_null() && prev!=self.hwnd && GetForegroundWindow()==self.hwnd && IsWindow(Some(prev)).as_bool() {
                let _=SetForegroundWindow(prev);
            }
        }
        self.dirty=true;
    }
    unsafe fn tick_agents(&mut self, enabled: bool, settings: ai_quota::Settings, can_interrupt: bool, profiles: &[ai_quota::sources::Profile]) -> Result<()> { unsafe {
        let (old_visible, old_editing) = (self.agent_visible(), self.agent_view().editing);
        let (changed, appeared, question) = if enabled {
            let agent = self.agent.get_or_insert_with(Box::default);
            let readings = self.ai_quota.as_deref().map_or(&[][..], ai_quota::Monitor::readings);
            agent.poll(settings, readings, profiles)
        } else {
            self.agent = None;
            (old_visible, false, false)
        };
        if old_editing && !self.agent_view().editing {self.end_agent_edit(false,true);}
        if !changed {return Ok(());}
        let surface_ended=old_visible&&!self.agent_visible();
        if surface_ended && self.selected==agent_island::ID {
            if let Some(previous)=self.agent_previous.take(){self.selected=previous;}else{self.selected="music".into();}
        }
        if !self.agent_visible() {self.agent_previous=None;}
        self.refresh_components();
        if (appeared||question) && can_interrupt && !self.user_hidden && self.components.iter().any(|id|id==agent_island::ID) {
            if self.selected!=agent_island::ID {
                self.agent_previous=Some(self.selected.clone());
                self.select_component(agent_island::ID,1);
            }
            if question && !self.expanded { self.agent_auto_open=true; self.held=true; self.retarget(true); }
        }
        if self.agent_auto_open && self.agent_view().prompt.is_none() {
            self.agent_auto_open=false;
            self.held=false;
            self.retarget(false);
        }
        if surface_ended {
            self.position()?;
        }
        self.dirty=true;
        Ok(())
    }}
    fn cancel_quota_notice(&mut self, id: &str) {
        self.dirty |= self.alerts.cancel_prefix(&format!("quota:{id}"));
        self.dirty |= self.alerts.cancel_prefix(&format!("quota:balance:{id}:"));
        self.top_popup.cancel_alert_prefix(&format!("quota:{id}"));
        self.top_popup.cancel_alert_prefix(&format!("quota:balance:{id}:"));
    }
    /// Temporary expansion/collapse diagnostics, gated by an environment variable.
    /// Writes one JSON line per sampled frame to `LYRICISLAND_DIAG_LOG` so the
    /// morph channels can be compared without a debugger attached.
    fn diag(&self, tag: &str) {
        let Some(path) = std::env::var_os("LYRICISLAND_DIAG_LOG") else { return; };
        use std::io::Write as _;
        let (shape, shape_radius) = self.shape();
        let line = json!({
            "t": self.start.elapsed().as_secs_f64() * 1000.,
            "tag": tag,
            "expanded": self.expanded,
            "held": self.held,
            "pressed": self.pressed,
            "hover": self.hover,
            "userHidden": self.user_hidden,
            "mini": self.mini(),
            "opacity": self.opacity,
            "reveal": self.frame.card_reveal,
            "content": self.frame.content_opacity,
            "trans": self.transition.as_ref().map(|t| json!({
                "ms": self.sampled_ms,
                "dur": t.duration_ms,
                "endReveal": t.end.card_reveal,
                "endContent": t.end.content_opacity,
            })),
            "morph": {
                "active": self.island_morph.active(),
                "mode": format!("{:?}", self.island_morph.mode()),
                "presentation": {
                    "x": self.island_morph.presentation(self.start.elapsed().as_secs_f64(), self.layout.host).rect.x,
                    "y": self.island_morph.presentation(self.start.elapsed().as_secs_f64(), self.layout.host).rect.y,
                    "w": self.island_morph.presentation(self.start.elapsed().as_secs_f64(), self.layout.host).rect.w,
                    "h": self.island_morph.presentation(self.start.elapsed().as_secs_f64(), self.layout.host).rect.h,
                    "card_mix": self.island_morph.presentation(self.start.elapsed().as_secs_f64(), self.layout.host).card_mix,
                },
            },
            "card": {"x": self.layout.card.x, "y": self.layout.card.y, "w": self.layout.card.w, "h": self.layout.card.h},
            "host": {"w": self.layout.host.w, "h": self.layout.host.h},
            "shape": {"x": shape.x, "y": shape.y, "w": shape.w, "h": shape.h, "radius": shape_radius},
            "input": self.input_region,
            "dirty": self.dirty,
            "frames": self.render_frames,
        });
        if let Ok(mut f) = std::fs::OpenOptions::new().create(true).append(true).open(std::path::PathBuf::from(path)) {
            let _ = writeln!(f, "{}", line);
        }
    }
    unsafe fn tick(&mut self) -> Result<()> {
        self.poll_island_visibility(false)?;
        if self.fullscreen_suppressed && self.last_tick.elapsed() < Duration::from_millis(125) {
            return Ok(());
        }
        if !self.demo {
            let settings = ai_quota::Settings::from_value(&self.settings["AiQuotaMonitor"]);
            if settings.enabled {
                let can_show = !self.session_locked && !self.island_suppressed() && self.practice.is_none() && !self.flag("PauseNotifications", false);
                let profiles = ai_quota::profiles(&self.settings["AiQuotaSources"]);
                self.tick_agents(self.practice.is_none() && !self.session_locked, settings, can_show, &profiles)?;
                let monitor = self.ai_quota.get_or_insert_with(Box::default);
                let activity = self.agent.as_deref().and_then(agent_island::Monitor::activity);
                let alerts = monitor.poll(settings, can_show, &profiles, &self.data, activity);
                for id in monitor.take_ended() { self.cancel_quota_notice(&id); }
                for alert in alerts {
                    if self.wake_for_transient_notice() { self.alerts.enqueue(alert); }
                }
            } else if self.agent.is_some() || self.ai_quota.is_some() {
                self.tick_agents(false, settings, false, &[])?;
                self.ai_quota = None;
                self.cancel_quota_notice("");
            }
        }
        self.practice_expiry();
        if self.module_updates.tick(){self.dirty=true;}
        self.reap_center();
        self.verify_center_visibility();
        self.ensure_widget_host();
        if !self.fullscreen_suppressed && self.opacity > 0.001 {
            self.last_visible = Instant::now();
        }
        // Keep a short reuse window for stacked notices, but release the device
        // while hidden instead of retaining surface/atlas memory for 20 seconds.
        if self.renderer.is_some()
            && (self.fullscreen_suppressed || (self.opacity <= 0.001 && self.fade_to <= 0.001))
            && self.last_visible.elapsed() >= Duration::from_secs(8)
            && !self.banner.visible()
            && !self.osd_banner.visible()
            && !self.bottom_osd.visible()
            && (self.fullscreen_suppressed || self.queue.is_empty())
            && !self.cover_loader.busy()
            && !self.updates.busy()
        {
            self.renderer = None;
            self.renderer_generation += 1;
        }
        self.bottom_osd.tick()?;
        self.top_popup.refresh_source_icon(&mut self.notification_icons);
        match self.top_popup.tick()? {
            Some(top_popup::Event::ClickNotice(notice, todo)) => {
                if !self.notification_preview {
                    self.activate_notice(&notice, &todo);
                }
            }
            Some(top_popup::Event::CopyCode(code)) => {
                let res = verification_code::copy(&code, self.hwnd);
                self.top_popup
                    .set_copy_feedback(res.is_ok(), res.err().unwrap_or_default());
            }
            Some(top_popup::Event::RecordHydration) => {
                match self.record_hydration() {
                    Ok(_) => {
                        self.top_popup.dismiss();
                        self.dirty = true;
                    }
                    Err(message) => self.error = Some(message),
                }
            }
            None => {}
        }

        if self
            .updates
            .tick(self.flag("AutoCheckUpdatesEnabled", true), self.demo)
        {
            self.dirty = true;
        }
        if self.updates.reminder && self.practice.is_none() {
            self.update_card_deleted = false;
            self.updates.reminder = false;
            if !self.flag("PauseNotifications", false) {
                if self.selected != "update" {
                    self.update_return = self.selected.clone();
                }
                self.refresh_components();
                self.select_component("update", 1);
                self.update_until = Some(Instant::now() + Duration::from_secs(8));
                self.user_hidden = false;
                self.hidden_mini = false;
                self.fade(1.);
            }
        }
        if self
            .update_until
            .is_some_and(|until| Instant::now() > until)
            && !self.updates.busy()
            && !self.held
        {
            self.update_until = None;
            let previous = self.update_return.clone();
            self.select_component(&previous, -1);
            self.manual_until = None;
        }
        let gates = devices::Gates {
            master: self.flag("DeviceRemindersEnabled", true)
                && !self.flag("PauseNotifications", false),
            disconnect: self.flag("DeviceDisconnectRemindersEnabled", true),
            headphones: self.flag("HeadphoneConnectionRemindersEnabled", true),
            speaker: self.flag("SpeakerConnectionRemindersEnabled", true),
            gamepad: self.flag("GamepadConnectionRemindersEnabled", true),
            mouse: self.flag("MouseConnectionRemindersEnabled", true),
            keyboard: self.flag("KeyboardConnectionRemindersEnabled", true),
        };
        for event in self.devices.poll(&gates) {
            if !self.flag("PauseNotifications", false) {
                self.enqueue_device(&event);
            }
            self.record_history("device", &event.notice(), None);
        }
        if !self.fullscreen_suppressed {
            let enabled = self.flag("SystemStateHintsEnabled", true) && !self.flag("PauseNotifications", false);
            for hint in self.osd.poll(enabled, enabled) {
                self.show_osd(hint, false);
            }
        }
        let now = Instant::now();
        let dt = now.duration_since(self.last_tick);
        self.last_tick = now;
        self.advance_timers(Instant::now());
        if self.last_context_poll.elapsed()>=Duration::from_secs(1){
            self.last_context_poll=Instant::now();
            if !self.demo {
                let sample = self.screen_time.poll(self.last_context_poll,awake_ms(),self.session_locked);
                if self.reminder_plugins.enabled() {
                    self.tick_reminder_plugins(sample, self.foreground_fullscreen || taskbar::blocks_wellness_interrupt());
                }
            }
            self.widget_metrics.poll();
            if let Some(widgets) = &mut self.widgets {
                widgets.poll();
            }
            let mut placements = Vec::new(); // The synthetic placement serves only island weather.
            let city=self.weather_city();
            if !city.is_empty(){
                placements.push(dotisle_domain::desktop_widgets::Placement{id:"island-weather".into(),kind:dotisle_domain::desktop_widgets::Kind::Weather,
                    size:Default::default(),style:Default::default(),config:dotisle_domain::widget_config::Config{city:city.to_owned(),..Default::default()},x:0,y:0,width:0.,height:0.,hidden:false,revision:1,material:String::new(),opacity:1.0,stack_id:String::new(),stack_order:0,display_position:None});
            }
            self.shared_widget_data.poll(&placements, true);
            let m=&self.widget_metrics.value;
            let device_alerts=self.device_watch.update(&m.wireless_devices,m.wireless_updated_at,m.wireless_status=="ready");
            if self.alerts.refresh_devices(&self.device_watch){self.dirty=true;}
            if gates.master&&!self.flag("PauseNotifications",false){
                for alert in device_alerts{
                    let allowed=match alert.icon.as_str(){"Headphones"=>gates.headphones,"Speaker"=>gates.speaker,"Mouse"=>gates.mouse,"Keyboard"=>gates.keyboard,"Gamepad"=>gates.gamepad,_=>true};
                    if allowed && self.wake_for_transient_notice(){self.alerts.enqueue(alert);}
                }
            }
            let epoch=std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap_or_default().as_secs() as i64;
            if self.flag("WeatherAlertsEnabled",true)&&!self.flag("PauseNotifications",false){
                for alert in self.weather_watch.poll(&self.shared_widget_data.value["island-weather"],epoch){if self.wake_for_transient_notice(){self.alerts.enqueue(alert);}}
            }
        }
        if self.greeting_pending{
            let waiting=!self.weather_city().is_empty()&&self.shared_widget_data.value["island-weather"]["temperature"].is_null()
                &&self.start.elapsed()<Duration::from_secs(8);
            if !waiting{self.greeting_pending=false;self.show_greeting();}
        }
        if self.last_checkpoint.elapsed() >= Duration::from_secs(15) {
            if self.timers.items.iter().any(|t| t.running) {
                let _ = self.timers.persist();
            }
            self.last_checkpoint = Instant::now();
        }
        if self.last_history_prune.elapsed() >= Duration::from_secs(3600) {
            self.last_history_prune = Instant::now();
            self.history.prune(
                self.settings["NotificationHistoryDays"]
                    .as_u64()
                    .unwrap_or(7)
                    .clamp(1, 30) as u32,
                std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .unwrap_or_default()
                    .as_secs() as i64,
            );
        }
        if let Some((version, result, preview)) = self.cover_loader.poll(&self.data) {
            if version == self.cover_version {
                match result {
                    Ok(prepared) => {
                        self.cover_preview = preview;
                        if let Some(wake) = &self.settings_wake { wake.signal(); }
                        if let Some(r) = &mut self.renderer {
                            r.apply_cover(prepared);
                        } else {
                            self.pending_cover = Some(prepared);
                        }
                        self.cover_start = Instant::now();
                        self.sync_bottom_material();
                        self.dirty = true;
                    }
                    Err(e) => self.error = Some(e),
                }
            }
        }
        if !self.fullscreen_suppressed {
            self.tick_component_motion(dt);
        }
        self.poll_notifications();
        self.poll_media(false);
        if self.fullscreen_suppressed {
            self.poll_reminders();
            return Ok(());
        }
        self.tick_island(dt)
    }
    fn tick_component_motion(&mut self, dt: Duration) {
        let old_panel = self.panel.clone();
        self.refresh_components();
        if self.panel != old_panel {
            self.dirty = true;
        }
        if self.todo_work.undo_expired(Instant::now()) { self.dirty = true; }
        if self.todo_work.feedback.as_ref().is_some_and(|(_, until)| *until <= Instant::now()) { self.todo_work.feedback = None; self.dirty = true; }
        if let Some(queue) = self.music_queue.as_mut() {
            // A real list scrolls with the same damping as the todo stage. With no
            // provider there is nothing to scroll, so this stays inert.
            let max = island_work::music_queue_max_scroll(queue.items.len());
            queue.scroll_target = queue.scroll_target.clamp(0., max);
            if (queue.scroll_target - queue.scroll).abs() > 0.15 {
                let alpha = 1. - (-18. * dt.as_secs_f64().clamp(0., 0.1)).exp();
                queue.scroll += (queue.scroll_target - queue.scroll) * alpha;
                self.dirty = true;
            } else if queue.scroll != queue.scroll_target {
                queue.scroll = queue.scroll_target;
                self.dirty = true;
            }
        }
        if (self.music_queue.is_some() || self.music_queue_at.elapsed() < Duration::from_millis(220)) && self.music_queue_at.elapsed() < Duration::from_secs(1) { self.dirty = true; }
        // 待办滚轮平滑阻尼追随与边界约束
        if self.selected == "todos" {
            let count = self.panel.as_ref().map(|p| p.tasks.len()).unwrap_or(0);
            let max = if self.a1_panel_shell() { layout::a1_todo_max_scroll(self.layout.card.h, count) } else { layout::todo_max_scroll(self.layout.card.h, count) };
            self.todo_scroll_target = self.todo_scroll_target.clamp(0., max);
            if (self.todo_scroll_target - self.todo_scroll).abs() > 0.15 {
                let alpha = 1. - (-18. * dt.as_secs_f64().clamp(0., 0.1)).exp();
                self.todo_scroll += (self.todo_scroll_target - self.todo_scroll) * alpha;
                self.dirty = true;
            } else if self.todo_scroll != self.todo_scroll_target {
                self.todo_scroll = self.todo_scroll_target;
                self.dirty = true;
            }
        } else if self.todo_scroll != 0. || self.todo_scroll_target != 0. {
            self.todo_scroll = 0.;
            self.todo_scroll_target = 0.;
        }
        let glow_target = self.glow_target();
        let animate = self.flag("Animation", true);
        if self.glow.tick(dt.as_secs_f64(), glow_target, animate) {
            self.dirty = true;
        }
        if self.switching && self.slide.tick(dt.as_secs_f64()) {
            self.dirty = true;
        }
        if self.slide.value == 0. {
            self.switching = false;
        }
    }
    unsafe fn poll_notifications(&mut self) {
        let events = self
            .notification_listener
            .as_ref()
            .map(|l| l.events.try_iter().collect::<Vec<_>>())
            .unwrap_or_default();
        for event in events {
            match event {
                notifications::Event::MessageHint(hint) => {
                    let policy=notifications::Policy::from_settings(&self.settings);
                    // 消息提示独立于通知总开关，仅在用户暂停提醒时静音。
                    if !policy.paused&&policy.permits(&hint.app_id,&hint.app_name)&&!self.session_locked&&self.wake_for_transient_notice(){
                        let mut alert = capsule_alert::Alert::message(&hint.app_id, &hint.app_name, hint.icon.as_deref());
                        alert.source_id = hint.source_id.or(Some(hint.app_id));
                        self.alerts.enqueue(alert);
                    }
                }
                notifications::Event::State(state) => {
                    self.notification_state = state;
                }
                // Banners are queued rather than shown directly: showing each one on
                // arrival would make a burst of messages overwrite the previous one.
                notifications::Event::Notice(notice) => {
                    // Ignore content from a stale pre-5.2.1 notification module.
                    if notice.app_id.eq_ignore_ascii_case("WeChat") { continue }
                    let policy = notifications::Policy::from_settings(&self.settings);
                    if policy.should_show() && policy.permits(&notice.app_id, &notice.app_name) {
                        let code = if self.flag("VerificationCodeEnabled", true) {
                            verification_code::extract_from_notice(
                                &notice.app_name,
                                &notice.title,
                                &notice.body,
                            )
                        } else {
                            None
                        };
                        if let Some(code)=code{
                            if !self.session_locked{
                                let mut alert=capsule_alert::Alert::verification(&notice.app_id,&notice.app_name,code);
                                alert.source_id=Some(notice.icon_source().to_owned());
                                if !self.taskbar_mode()&&self.alerts.visible(){
                                    let (base,rad)=self.shape();
                                    let now=self.start.elapsed().as_secs_f64();
                                    if self.alerts.preempt_or_enqueue(alert,base,rad,self.layout.host.w,self.layout.capsule.y,now,self.flag("Animation",true)){
                                        self.hide_at=None;self.fade(1.);self.dirty=true;
                                    }
                                }else if self.wake_for_transient_notice(){
                                    self.alerts.enqueue(alert);
                                }
                            }
                        }else{
                            // 手动隐藏期间也正常入队新通知，弹窗展示后再自动退回隐藏态
                            if !self.flag("PauseNotifications", false) {
                                self.enqueue(Queued{notice:notice.clone(),todo:None,chime:true});
                            }
                            self.record_history("notice", &notice, None);
                        }
                    }
                }
            }
        }
        if self.flag("PauseNotifications", false) {
            if self.banner.visible() {
                let (r, rad) = self.shape();
                self.banner.dismiss(
                    r,
                    rad,
                    self.start.elapsed().as_secs_f64(),
                    self.flag("Animation", true),
                    self.base_needed(),
                );
            }
            if self.selected == "update"
                && self.opacity > 0.001
                && self
                    .panel
                    .as_ref()
                    .is_some_and(|p| p.running && p.progress < 0.)
                && self.flag("Animation", true)
            {
                self.dirty = true;
            }
            if self.osd_banner.visible() {
                let (r, rad) = self.shape();
                self.osd_banner.dismiss(
                    r,
                    rad,
                    self.start.elapsed().as_secs_f64(),
                    self.flag("Animation", true),
                    self.base_needed(),
                );
            }
            self.bottom_osd.clear();
            self.top_popup.clear();
            // Nothing may be presented or chimed while paused. Reminders stay
            // unmarked, so they are re-checked once notifications resume.
            self.queue.retain(|e| e.todo.is_some());
        }
    }
    fn poll_media(&mut self, state_request: bool) {
        let seek_pending = self.snapshot["mediaCommand"]["action"] == "seek"
            && matches!(self.snapshot["mediaCommand"]["state"].as_str(), Some("queued" | "pending"));
        let mut poll_interval = if state_request {
            Duration::ZERO
        } else if self.snapshot["isPlaying"] == true || seek_pending {
            Duration::from_millis(32)
        } else if self.snapshot["track"].is_object() {
            Duration::from_millis(250)
        } else {
            Duration::from_millis(400)
        };
        if self.fullscreen_suppressed {
            poll_interval = Duration::from_millis(500);
        } else if self.foreground_fullscreen {
            poll_interval = poll_interval.max(Duration::from_millis(125));
        }
        if self.last_poll.elapsed() >= poll_interval {
            self.poll()
        }
    }
    unsafe fn tick_island(&mut self, dt: Duration) -> Result<()> {
        if let Some(t) = self.transition {
            self.sampled_ms = self.transition_start.elapsed().as_secs_f64() * 1000.;
            self.frame = t.sample(self.sampled_ms);
            self.dirty = true;
            if self.sampled_ms >= t.duration_ms {
                self.transition = None;
                self.frame = t.end;
            }
        }
        // A completed or cleared transition must leave a terminal frame. If any
        // path drops the transition while the surface is mid-morph, the stacked
        // card would otherwise keep painting between the capsule and the card
        // (expanded=false while a half-size music card stays on screen).
        if self.transition.is_none() {
            let settled = if self.expanded {
                Frame::expanded()
            } else {
                Frame::hidden(self.options())
            };
            if self.frame.values() != settled.values() {
                self.frame = settled;
                self.diag("terminal-frame");
                self.dirty = true;
            }
        }
        if self.custom_from.is_some() {
            self.dirty = true;
            if self.custom_start.elapsed().as_secs_f64() >= 0.23 {
                self.custom_from = None;
            }
        }
        if let Some(start) = self.music_start {
            self.dirty = true;
            if start.elapsed() >= Duration::from_millis(230) {
                self.music_start = None;
            }
        }
        let target_height = self.card_height();
        if target_height+72.>self.layout.host.h {self.layout.host.h=target_height+72.;unsafe{let _=self.position();}}
        if (self.layout.card.h - target_height).abs() > 0.01 {
            let weight = if self.selected == "music" && self.panel.is_none() {
                1.
            } else if self.flag("Animation", true) {
                1. - (-dt.as_secs_f64() * 26.).exp()
            } else {
                1.
            };
            self.layout.card.h += (target_height - self.layout.card.h) * weight;
            if (self.layout.card.h - target_height).abs() < 0.1 {
                self.layout.card.h = target_height;
            }
            self.dirty = true;
        }
        if !self.banner.visible()
            && self.hide_at.is_some_and(|t| Instant::now() >= t)
            && self.transition.is_none()
            && !self.island_morph.active()
        {
            self.hide_at = None;
            if !self.base_needed() { self.fade(0.); }
        }
        if (self.opacity - self.fade_to).abs() > 0.00001 {
            let appearing = self.fade_to > self.fade_from;
            let dur = if appearing { 0.22 } else { 0.17 };
            let t = if self.flag("Animation", true) {
                (self.fade_start.elapsed().as_secs_f64() / dur).min(1.)
            } else {
                1.
            };
            // Apple 非对称显隐曲线：淡入使用 Quintic 四次缓出迅速聚焦，淡出平稳收束
            let eased = if appearing {
                1. - (1. - t).powi(4)
            } else {
                motion::cubic_out(t)
            };
            self.opacity = self.fade_from + (self.fade_to - self.fade_from) * eased;
            self.dirty = true;
        }
        let mut pt = POINT::default();
        let interactive_surface = self.opacity >= 0.01;
        let edge_watch = !self.flag("TaskbarModeEnabled", false)
            && self.flag("EdgeHoverRevealEnabled", false)
            && (self.user_hidden || self.edge_revealed);
        if interactive_surface || self.dragging.is_some() || edge_watch {
            let _ = GetCursorPos(&mut pt);
        }
        let (hit, next_cursor) = if interactive_surface {
            let mut local = pt;
            let _ = ScreenToClient(self.hwnd, &mut local);
            let scale = GetDpiForWindow(self.hwnd).max(96) as f64 / 96.;
            let lx = local.x as f64 / scale;
            let ly = local.y as f64 / scale;
            let h = self.hit(lx, ly);
            (h, (h >= 0).then_some((lx, ly)))
        } else { (-1, None) };
        let inside = hit >= 0;
        let cursor_moved = match (self.cursor_pos, next_cursor) {
            (Some((ax, ay)), Some((bx, by))) => (ax - bx).abs() >= 1.5 || (ay - by).abs() >= 1.5,
            (None, None) => false,
            _ => true,
        };
        if cursor_moved {
            self.cursor_pos = next_cursor;
            if self.expanded || self.banner.visible() || self.alerts.visible() {
                self.dirty = true;
            }
        }
        if edge_watch && !self.demo && self.practice.is_none() {
            let monitor = self.target_monitor();
            let mut info = MONITORINFO {
                cbSize: std::mem::size_of::<MONITORINFO>() as u32,
                ..Default::default()
            };
            let _ = GetMonitorInfoW(monitor, &mut info);
            let scale = GetDpiForWindow(self.hwnd).max(96) as f64 / 96.;
            let cx_frac = if self.flag("Floating", false) {
                self.settings["CenterX"].as_f64().unwrap_or(0.5)
            } else {
                0.5
            };
            let in_zone = edge_hit_test(pt, info.rcMonitor, self.layout.capsule.w, cx_frac, scale);
            self.step_edge_reveal(in_zone, inside, Instant::now());
        } else {
            self.edge_hover_since = None;
            self.edge_leave_since = None;
        }
        if inside {
            if let Some(t) = self.manual_until.as_mut() {
                *t = Instant::now() + Duration::from_secs(6);
            }
        }
        self.track_pointer_presence(inside);
        if self.swipe.is_none()
            && !self.banner.visible()
            && self
                .leave_at
                .is_some_and(|t| t.elapsed() >= Duration::from_millis(1200))
        {
            self.leave_at = None;
            if !self.held && (self.practice.is_none() || self.practice_step() == Some(PracticeStep::HoverCollapse)) {
                let was_expanded = self.expanded;
                self.retarget(false);
                if was_expanded && !self.expanded { self.practice_event(PracticeStep::HoverCollapse); }
            }
        }
        let reduce = !self.flag("Animation", true);
        self.music_controls.target = if self.expanded
            && self.selected == "music"
            && (inside || self.seeking || self.pressed > 0)
        {
            1.
        } else {
            0.
        };
        if self.music_controls.tick(dt.as_secs_f64(), reduce) {
            self.dirty = true;
        }
        self.feedback_moving = false;
        for (i, state) in self.feedback.iter_mut().enumerate() {
            state.target = if self.pressed > 0 && self.pressed == i as i32 {
                0.12
            } else if self.hover > 0 && self.hover == i as i32 {
                0.08
            } else {
                0.
            };
            self.feedback_moving |= state.tick(dt.as_secs_f64(), reduce);
        }
        self.play_shape.target = if self.snapshot["isPlaying"] == true {
            1.
        } else {
            0.
        };
        self.feedback_moving |= self.play_shape.tick(dt.as_secs_f64(), reduce);
        if self.feedback_moving {
            self.dirty = true;
        }
        // 展开卡右上角显示当前占用播放器的应用图标：媒体会话 `sourceId`（Win32
        // 播放器通常是 exe 路径，UWP 是 AUMID）交给通知图标缓存异步解析；没有
        // 可用会话时回退到默认的红底音符角标。
        let icon_source = self.snapshot["sourceId"]
            .as_str()
            .filter(|s| !s.trim().is_empty())
            .or_else(|| self.snapshot["activeSource"].as_str())
            .or_else(|| self.snapshot["track"]["sourceApp"].as_str())
            .unwrap_or("");
        if icon_source != self.music_source_icon_for {
            let pixels = crate::app_icon::pixels(
                30. * unsafe { GetDpiForWindow(self.hwnd).max(96) as f64 } / 96.,
            );
            match self.notification_icons.get(icon_source, pixels) {
                crate::app_icon::Lookup::Ready(icon) => {
                    self.music_source_icon = Some(icon.image);
                    self.music_source_icon_for = icon_source.into();
                    self.dirty = true;
                }
                crate::app_icon::Lookup::Missing(_) => {
                    self.music_source_icon = None;
                    self.music_source_icon_for = icon_source.into();
                    self.dirty = true;
                }
                crate::app_icon::Lookup::Pending => {}
            }
        }
        // ColorOS 17 拖拽拉伸 / 按压回弹 / 松手回弹：每帧步进弹簧。dt 封顶 0.032s，
        // 避免长时间空闲后第一帧跳变；未 settle 时保持主循环连续唤醒。
        let drag_dt = dt.as_secs_f64().min(0.032);
        let mut drag_moving = false;
        drag_moving |= self.drag_offset_x.tick(drag_dt, reduce);
        drag_moving |= self.drag_offset_y.tick(drag_dt, reduce);
        drag_moving |= self.drag_scale_x.tick(drag_dt, reduce);
        drag_moving |= self.drag_scale_y.tick(drag_dt, reduce);
        self.drag_moving = drag_moving;
        if self.drag_moving {
            self.dirty = true;
        }
        // 原地液体拖拽只改画面弹簧，窗口矩形在拖拽期间与释放后都保持不动。
        if self.settings["IslandColorSource"] == "System" {
            let accent = theme_accent::system_accent();
            if self.last_dynamic_system != accent {
                self.last_dynamic_system = accent;
                self.dirty = true;
            }
        }
        if self.hover != hit {
            self.hover = hit;
            self.hover_since = Instant::now();
            self.dirty = true;
        }
        if matches!(hit, volume::BUTTON | volume::RAIL) {
            if !self.demo && !self.volume_dragging {
                let old = (self.volume.level, self.volume.muted);
                self.volume.refresh(false);
                self.dirty |= old != (self.volume.level, self.volume.muted);
            }
        } else { self.volume.leave(); }
        let tooltip = (hit == 6 || hit == 51 || hit == layout::ACTIVITY_CLOSE) && self.hover_since.elapsed() >= Duration::from_millis(450);
        if self.tooltip_visible != tooltip {
            self.tooltip_visible = tooltip;
            self.dirty = true;
        }
        let left = GetAsyncKeyState(VK_LBUTTON.0 as i32) < 0;
        if self.practice.is_none() && !self.banner.visible() && left && !self.last_left && !inside && self.expanded {
            self.held = false;
            self.retarget(false)
        }
        self.last_left = left;
        // A new lyric or a cover flip deserves the panel rate. Steady playback only moves
        // the progress bar and the activity bars, so it is capped — a 144 Hz panel used to
        // buy 144 full Vello scene rebuilds a second for motion nobody can resolve.
        let arriving = self.lyric_start.elapsed() < Duration::from_millis(220)
            || (self.expanded
                && self.flag("Animation", true)
                && (self.cover_start.elapsed() < Duration::from_millis(300)
                    || self.track_start.elapsed() < Duration::from_millis(850)));
        if !self.island_suppressed() && self.opacity > 0.001 && arriving {
            self.dirty = true;
        } else if !self.island_suppressed() && self.opacity > 0.001
            && (self.snapshot["isPlaying"] == true
                || self.auxiliary_state().0
                || self.panel.as_ref().is_some_and(|p| p.running)
                || self.cover_start.elapsed() < Duration::from_millis(850)
                || self
                    .renderer
                    .as_ref()
                    .is_some_and(|r| r.colors_moving(self.start.elapsed().as_secs_f64())))
            && self.flag("Animation", true)
            && self.continuous_last.elapsed() >= frame_pacing::continuous_interval()
        {
            self.dirty = true;
        }
        // A message waiting in the queue takes over the surface it already has. Closing
        // first would morph the card back to the capsule and out again, which reads as the
        // island growing and shrinking on its own.
        if !self.fullscreen_suppressed && self.banner.visible()
            && !self.queue.is_empty()
            && (!self.user_hidden || self.restore_hidden)
            && !self.flag("PauseNotifications", false)
            && self.banner.due(self.start.elapsed().as_secs_f64())
        {
            if let Some(q) = self.queue.pop_front() {
                self.show_notice(q.notice, false, q.todo, q.chime);
            }
        }
        if self.banner.visible() {
            let (r, rad) = self.shape();
            self.banner.tick(
                r,
                rad,
                self.start.elapsed().as_secs_f64(),
                inside,
                self.flag("Animation", true),
                self.base_needed(),
            );
            self.dirty = true;
            if !self.banner.visible() {
                self.banner_todo = None;
                self.last_poll = Instant::now() - Duration::from_secs(1);
                self.finish_transient();
            }
        }
        if self.practice.is_none() && self.alerts.pending() && (self.user_hidden || self.flag("PauseNotifications", false)) {
            for kind in reminder_plugins::Kind::ALL { self.alerts.remove_pending(kind.alert_key()); }
        }
        let about_to_present_wellness = !self.alerts.visible() && !self.banner.visible() && !self.osd_banner.visible()
            && !self.top_popup.visible() && !self.island_suppressed() && self.alerts.next_wellness();
        if !self.demo && self.alerts.has_wellness() && (about_to_present_wellness || self.last_wellness_guard_check.elapsed() >= Duration::from_millis(150)) {
            self.last_wellness_guard_check = Instant::now();
            if taskbar::blocks_wellness_interrupt() {
                self.suppress_wellness_interrupt();
            }
        }
        if self.alerts.visible(){
            let(r,rad)=self.shape();
            if self.flag("PauseNotifications",false)||self.user_hidden||self.session_locked{
                self.alerts.clear(r,rad,self.start.elapsed().as_secs_f64(),self.flag("Animation",true));
            }
            self.alerts.tick(r,rad,self.start.elapsed().as_secs_f64(),self.flag("Animation",true));self.dirty=true;
            if !self.alerts.visible(){self.finish_transient();}
        }
        if self.taskbar_mode()
            && !self.island_suppressed()
            && !self.alerts.visible()
            && !self.alerts.next_taskbar_island_only()
            && !self.top_popup.visible()
            && !self.user_hidden
            && !self.session_locked
            && !self.flag("PauseNotifications", false)
        {
            if let Some(alert) = self.alerts.pop_next_taskbar() {
                let font = self.base.join("Assets/Fonts/NotoSansSC.ttf");
                let animate = self.flag("Animation", true);
                let theme = self.hint_theme();
                let monitor = self.target_monitor();
                if let Err(e) = unsafe {
                    self.top_popup.show_alert(alert, monitor, &font, animate, theme)
                } {
                    self.error = Some(e.to_string());
                }
            }
        } else if self.practice.is_none() && !self.island_suppressed() && !self.top_popup.visible()
            && (!self.taskbar_mode() || self.alerts.next_island_only())
            && !self.banner.visible()&&!self.osd_banner.visible()&&!self.alerts.visible()
            &&!self.user_hidden&&!self.session_locked&&!self.flag("PauseNotifications",false){
            if self.alerts.pending() { self.ensure_renderer()?; }
            let(r,rad)=self.shape();
            if self.alerts.begin_at(r,rad,self.layout.host,self.layout.capsule.y,self.start.elapsed().as_secs_f64(),self.flag("Animation",true),self.layout.anchors_bottom()){
                self.hide_at=None;self.fade(1.);self.dirty=true;
            }
        }
        if self.osd_banner.visible() {
            let (r, rad) = self.shape();
            self.osd_banner.tick(
                r,
                rad,
                self.start.elapsed().as_secs_f64(),
                false,
                self.flag("Animation", true),
                self.base_needed(),
            );
            self.dirty = true;
            if !self.osd_banner.visible() {
                self.finish_transient();
            }
        }
        // Collapsed capsule: retarget only when an input actually changed, then
        // advance the spring. Measurement is cached inside the renderer.
        let compact_key = format!(
            "{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}",
            self.selected,
            format!("{}|{}", self.lyric, self.settings["IslandFontFamilyRender"]),
            self.compact_secondary,
            self.settings["FontSize"],
            self.settings["CompactWidth"],
            self.flag("AutoCompactWidth", false),
            self.settings["AutoCompactMaxWidth"],
            self.flag("Animation", true),
            self.mini(),
            self.renderer.as_ref().map(|r| r.dpi).unwrap_or(96.),
            self.settings["ClassicCapsuleMaterial"],
            self.flag("DynamicColorHighContrast", false)
        );
        let auto = self.flag("AutoCompactWidth", false);
        let has_lyric = self.snapshot["track"].is_object()
            && self.snapshot["frame"]["currentLine"]
                .as_str()
                .is_some_and(|s| !s.trim().is_empty());
        // Keep the last measured geometry through a transient empty player/lyric frame.
        // Content itself is still updated immediately by poll().
        if compact_key == self.compact_key || auto && self.selected == "music" && !has_lyric && self.compact_secondary.is_empty() && !self.compact_key.is_empty() && self.compact_size.height_target <= 40. {
            self.compact_stability.cancel();
        } else {
            match self.measure_compact_layout() {
                Ok(size) => {
                    // Never pump. Growth needs a short confirmation so one bad snapshot
                    // (a seek flashing a long line) cannot widen the capsule; a foreign line
                    // whose translation has not arrived yet gets a much longer contraction
                    // window, because shrinking now means growing back a beat later.
                    let translated = self.snapshot["frame"]["currentTranslation"]
                        .as_str()
                        .is_some_and(|t| !t.trim().is_empty());
                    let line = self.snapshot["frame"]["currentLine"].as_str().unwrap_or("");
                    let expects = self.flag("CompactTranslation", true)
                        && !self.mini()
                        && !translated
                        && line.chars().any(
                            |c| matches!(c as u32,0x3040..=0x30ff|0xac00..=0xd7af|0x0000..=0x024f),
                        );
                    let shrink = if expects { 0.18 } else { 0.10 };
                    let force = self.compact_key.is_empty() || !auto || self.selected != "music";
                    if self.compact_stability.ready_within(
                        &compact_key,
                        size,
                        (
                            self.compact_size.width_target,
                            self.compact_size.height_target,
                        ),
                        self.start.elapsed().as_secs_f64(),
                        force,
                        shrink,
                        0.04,
                    ) {
                        self.compact_key = compact_key;
                        self.apply_compact_target(size.0, size.1);
                    }
                }
                Err(e) => self.error = Some(e.to_string()),
            }
        }
        let dt = self.last_compact.elapsed().as_secs_f64();
        self.last_compact = Instant::now();
        if self.compact_size.moving() && self.compact_size.tick(dt, self.options().duration) {
            self.layout
                .set_compact(self.compact_size.width, self.compact_size.height);
            self.dirty = true;
        }
        if self.island_morph.active()
            && self.island_morph.mode() == morph_transition::IslandMode::Card
            && !self.expanded
            && self.transition.is_none()
        {
            // The card morph belongs to an opening gesture. Once the collapse has
            // settled, leaving it active would keep painting card content over the
            // capsule; cancel it so shape() and the input region return to 40 DIP.
            self.island_morph.cancel();
            self.input_region = None;
            self.diag("morph-cancel-card");
            self.dirty = true;
        }
        if self.island_morph.active() {
            let now = self.start.elapsed().as_secs_f64();
            match self.island_morph.mode() {
                morph_transition::IslandMode::Strip => {
                    self.island_morph.update_target(self.hidden_edge_rect(), 2.5, now);
                }
                morph_transition::IslandMode::Normal | morph_transition::IslandMode::Mini => {
                    let target_rect = self.layout.capsule;
                    let target_rad = self.capsule_corner_radius(target_rect.h);
                    self.island_morph.update_target(target_rect, target_rad, now);
                }
                morph_transition::IslandMode::Card => {
                    self.island_morph
                        .update_target(self.layout.card, self.options().radius, now);
                }
            }
            let _ = self.island_morph.tick(now);
            let _ = unsafe { self.sync_input_region() };
            self.dirty = true;
        }
        self.poll_reminders();
        // One banner at a time; the next one starts once the previous is gone.
        if !self.fullscreen_suppressed && self.practice.is_none() && !self.banner.visible() && !self.osd_banner.visible() && !self.alerts.visible() && !self.alerts.pending() && !self.top_popup.visible() && !self.flag("PauseNotifications", false) {
            if !self.queue.is_empty() && (self.flag("TaskbarModeEnabled", false) || self.wake_for_transient_notice()) {
                if let Some(q) = self.queue.pop_front() {
                    self.show_notice(q.notice, false, q.todo, q.chime);
                }
            }
        }
        if let (Some(notice), Some(renderer)) = (&self.banner.notice, &mut self.renderer) {
            self.dirty |= renderer.refresh_notification_icon(notice, &mut self.notification_icons);
        }
        if let Some(alert) = &mut self.alerts.active {
            self.dirty |= alert.refresh_source_icon(&mut self.notification_icons, GetDpiForWindow(self.hwnd).max(96));
        }
        if self.flag("Animation", true) && (self.compact_translation_motion.moving() || self.card_translation_motion.moving()) {
            self.dirty = true;
        }
        // 音乐播放、活跃计时或超长歌词横向滚动期间持续驱动重绘，确保收起态/展开态
        // 5 柱音浪与歌词涂色顺畅跳动；暂停播放时滚动仍按自己的时钟前进。
        if self.opacity > 0.001
            && self.flag("Animation", true)
            && !self.fullscreen_suppressed
            && !self.user_hidden
            && (self.snapshot["isPlaying"] == true
                || self.auxiliary_state().0
                || self.lyric_marquee_active())
        {
            self.dirty = true;
        }
        self.diag("tick");
        if self.dirty {
            if self.opacity > 0.001 || self.fade_from > 0.001 {
                self.draw()?;
                if self.opacity <= 0.001 {
                    self.fade_from = 0.;
                }
            } else {
                if !self.island_suppressed() {
                    self.sync_input_region()?;
                }
                self.dirty = false;
            }
        }
        Ok(())
    }
    unsafe fn poll_reminders(&mut self) {
        if self.demo { return; }
        if self.flag("TodoRemindersEnabled", true)
            && !self.flag("PauseNotifications", false)
            && self.last_schedule.elapsed() >= Duration::from_secs(1)
        {
            self.last_schedule = Instant::now();
            self.todo_now = todos::Now::local();
            match self.todos.poll(&self.todo_now) {
                Ok(due) => {
                    for todo in due { self.enqueue_todo(&todo); }
                }
                Err(error) => self.error = Some(error),
            }
        }
        self.poll_app_rules();
    }
    unsafe fn request(&mut self, r: Value) -> Value {
        if r["version"] != 1 {
            return json!({"success":false,"message":"请求版本无效"});
        }
        let command = r["command"].as_str().unwrap_or("");
        if matches!(
            command,
            "state" | "timerCreate" | "timerAction" | "timerWorkflowEdit" | "focusResume"
        ) {
            self.advance_timers(Instant::now());
        }
        match command {
            "moduleRefresh" => match self.module_updates.refresh() {
                Ok(()) => json!({"success":true}),
                Err(message) => json!({"success":false,"message":message}),
            },
            "moduleStage"=>match self.module_updates.stage(r["value"]["id"].as_str().unwrap_or(""),r["value"]["path"].as_str().unwrap_or("")){Ok(())=>json!({"success":true,"message":"正在校验模块"}),Err(e)=>json!({"success":false,"message":e})},
            "moduleRollback"=>match self.module_updates.rollback(r["value"]["id"].as_str().unwrap_or("")){Ok(())=>json!({"success":true,"message":"正在校验备份"}),Err(e)=>json!({"success":false,"message":e})},
            "moduleCancel"=>match self.module_updates.cancel(){Ok(())=>json!({"success":true}),Err(e)=>json!({"success":false,"message":e})},
            "moduleApply"=>match self.module_updates.apply(r["value"]["callerSettingsPid"].as_u64().unwrap_or(0)as u32){Ok(())=>json!({"success":true}),Err(e)=>json!({"success":false,"message":e})},
            "media" => {
                let name = r["value"]["action"].as_str().unwrap_or("");
                if !["toggle", "previous", "next", "seek"].contains(&name) {
                    return json!({"success":false,"message":"无效的播放操作"});
                }
                let seconds = r["value"]["seconds"].as_f64().unwrap_or(if name == "seek" {
                    f64::NAN
                } else {
                    0.
                });
                if !seconds.is_finite() || seconds < 0. {
                    return json!({"success":false,"message":"播放进度无效"});
                }
                if self.demo {
                    if name == "seek" {
                        self.snapshot["positionSeconds"] = json!(seconds);
                    }
                    return json!({"success":true});
                }
                match self
                    .backend
                    .as_ref()
                    .ok_or_else(|| "播放服务尚未就绪".to_string())
                    .and_then(|backend| backend.enqueue(name, seconds))
                {
                    Ok(id) => json!({"success":true,"commandId":id,"pending":true}),
                    Err(message) => json!({"success":false,"message":message}),
                }
            }
            "todoRestore" => match self.todos.restore(&r["value"]) {
                Ok(()) => json!({"success":true,"message":"已恢复待办"}),
                Err(e) => json!({"success":false,"message":e}),
            },
            "testPointerSeek"
                if std::env::var("LYRICISLAND_TEST_PIPE")
                    .is_ok_and(|p| p.starts_with("LyricIsland.Settings.test.")) =>
            {
                let fraction = r["value"]["fraction"].as_f64().unwrap_or(0.5).clamp(0., 1.);
                let (shape, _) = self.shape();
                let scale = (shape.w / self.layout.card.w).min(shape.h / self.layout.card.h);
                let g = self.music_geometry();
                if g.progress_hit.w <= 0. {
                    return json!({"success":false,"message":"当前布局未显示播放进度"});
                }
                let dpi = GetDpiForWindow(self.hwnd).max(96) as f64 / 96.;
                let x = ((shape.x
                    + (shape.w - self.layout.card.w * scale) / 2.
                    + (g.track.x + g.track.w * fraction) * scale)
                    * dpi)
                    .round() as u16;
                let y = ((shape.y
                    + (shape.h - self.layout.card.h * scale) / 2.
                    + (g.progress_hit.y + g.progress_hit.h / 2.) * scale)
                    * dpi)
                    .round() as u16;
                let pos = LPARAM(((y as u32) << 16 | x as u32) as isize);
                let down = PostMessageW(Some(self.hwnd), WM_LBUTTONDOWN, WPARAM(1), pos);
                let up = PostMessageW(Some(self.hwnd), WM_LBUTTONUP, WPARAM(0), pos);
                json!({"success":down.is_ok()&&up.is_ok()})
            }
            "testVolumeSeed"
                if self.demo
                    && std::env::var("LYRICISLAND_TEST_PIPE")
                        .is_ok_and(|p| p.starts_with("LyricIsland.Settings.test.")) =>
            {
                let level = r["value"]["level"].as_u64().unwrap_or(60).min(100) as u8;
                self.volume.level = Some(level);
                self.volume.muted = false;
                json!({"success":true,"level":level})
            }
            "testTodoSeed"
                if self.demo
                    && std::env::var("LYRICISLAND_TEST_PIPE")
                        .is_ok_and(|p| p.starts_with("LyricIsland.Settings.test.")) =>
            {
                // Demo uses an empty Store path so it can never touch the user's
                // real todo file. Seed the in-memory list used by the live window
                // fixture instead, then rebuild the component list exactly like a
                // real save would.
                self.todo_now = todos::Now::local();
                let value = &r["value"];
                let id = format!("test-seed-{}", self.todos.items.len() + 1);
                self.todos.items.push(todos::Todo {
                    id: id.clone(),
                    title: value["title"].as_str().unwrap_or("switch rail fixture").into(),
                    content: String::new(),
                    date: value["date"].as_str().unwrap_or(&self.todo_now.date).into(),
                    time: value["time"].as_str().unwrap_or("23:59").into(),
                    daily: false,
                    color: todos::default_color(),
                    completed: false,
                    completed_date: None,
                    last_reminded_date: None,
                    snooze_until: None,
                });
                self.refresh_components();
                let count = self.todos.items.iter().filter(|t| !t.done(&self.todo_now)).count();
                json!({"success":true,"id":id,"todoCount":count})
            }
            "testSetHeld"
                if std::env::var("LYRICISLAND_TEST_PIPE")
                    .is_ok_and(|p| p.starts_with("LyricIsland.Settings.test.")) =>
            {
                self.held = r["value"]["held"].as_bool().unwrap_or(false);
                self.dirty = true;
                json!({"success":true,"held":self.held})
            }
            "testSystemVolume"
                if std::env::var("LYRICISLAND_TEST_PIPE")
                    .is_ok_and(|p| p.starts_with("LyricIsland.Settings.test.")) =>
            {
                json!({"success":true,"level":volume::probe_level()})
            }
            "testPointerClick"
                if std::env::var("LYRICISLAND_TEST_PIPE")
                    .is_ok_and(|p| p.starts_with("LyricIsland.Settings.test.")) =>
            {
                let (shape, _) = self.shape();
                let scale = GetDpiForWindow(self.hwnd).max(96) as f64 / 96.;
                let x_fraction = r["value"]["x"].as_f64().unwrap_or(0.5).clamp(0., 1.);
                let y_fraction = r["value"]["y"].as_f64().unwrap_or(0.25).clamp(0., 1.);
                let x = ((shape.x + shape.w * x_fraction) * scale).round() as u16;
                let y = ((shape.y + shape.h * y_fraction) * scale).round() as u16;
                let pos = LPARAM(((y as u32) << 16 | x as u32) as isize);
                let down = PostMessageW(Some(self.hwnd), WM_LBUTTONDOWN, WPARAM(1), pos);
                let up = PostMessageW(Some(self.hwnd), WM_LBUTTONUP, WPARAM(0), pos);
                json!({"success":down.is_ok()&&up.is_ok()})
            }
            "testAlertClick"
                if std::env::var("LYRICISLAND_TEST_PIPE")
                    .is_ok_and(|p| p.starts_with("LyricIsland.Settings.test.")) =>
            {
                let (rect, _, _) = self
                    .alerts
                    .banner
                    .presentation(self.start.elapsed().as_secs_f64());
                let x_fraction = r["value"]["x"].as_f64().unwrap_or(0.5).clamp(0., 1.);
                let y_fraction = r["value"]["y"].as_f64().unwrap_or(0.5).clamp(0., 1.);
                let scale = GetDpiForWindow(self.hwnd).max(96) as f64 / 96.;
                let x = ((rect.x + rect.w * x_fraction) * scale).round() as u16;
                let y = ((rect.y + rect.h * y_fraction) * scale).round() as u16;
                let pos = LPARAM(((y as u32) << 16 | x as u32) as isize);
                let down = PostMessageW(Some(self.hwnd), WM_LBUTTONDOWN, WPARAM(1), pos);
                let up = PostMessageW(Some(self.hwnd), WM_LBUTTONUP, WPARAM(0), pos);
                json!({"success":down.is_ok()&&up.is_ok(),"rect":rect,"x":x,"y":y})
            }
            "testDismissAlert"
                if std::env::var("LYRICISLAND_TEST_PIPE")
                    .is_ok_and(|p| p.starts_with("LyricIsland.Settings.test.")) =>
            {
                let (r, rad) = self.shape();
                self.alerts.dismiss(r, rad, self.start.elapsed().as_secs_f64(), self.flag("Animation", true));
                self.dirty = true;
                json!({"success":true})
            }
            "testClearAlerts"
                if std::env::var("LYRICISLAND_TEST_PIPE")
                    .is_ok_and(|p| p.starts_with("LyricIsland.Settings.test.")) =>
            {
                self.alerts = Default::default();
                unsafe { self.top_popup.clear(); }
                self.dirty = true;
                json!({"success":true})
            }
            "testHit"
                if std::env::var("LYRICISLAND_TEST_PIPE")
                    .is_ok_and(|p| p.starts_with("LyricIsland.Settings.test.")) =>
            {
                let x = r["value"]["x"].as_f64().unwrap_or(-1.);
                let y = r["value"]["y"].as_f64().unwrap_or(-1.);
                let (shape, radius) = self.shape();
                json!({"success":true,"hit":self.hit(x,y),"shape":shape,"radius":radius,
                    "expanded":self.expanded,"suppressed":self.island_suppressed(),
                    "opacity":self.opacity,"card":self.layout.card,
                    "hover":self.hover,"cursorInside":self.cursor_inside,
                    "morph":format!("{:?}",self.island_morph.mode()),"morphActive":self.island_morph.active()})
            }
            "testCompactFrame"
                if self.demo
                    && std::env::var("LYRICISLAND_TEST_PIPE")
                        .is_ok_and(|p| p.starts_with("LyricIsland.Settings.test.")) =>
            {
                let line = r["value"]["line"].as_str().unwrap_or("");
                let translation = r["value"]["translation"].as_str().unwrap_or("");
                if line.chars().count() > 512 || translation.chars().count() > 512 {
                    return json!({"success":false,"message":"测试歌词过长"});
                }
                self.snapshot["track"] = json!({"id":"compact-regression","title":"几何回归","artist":"DotIsle","durationSeconds":180.});
                self.snapshot["isPlaying"] = json!(true);
                self.snapshot["positionSeconds"] =
                    json!(r["value"]["position"].as_f64().unwrap_or(10.));
                self.snapshot["frame"] = json!({"currentLine":line,"currentTranslation":translation,"nextLine":"","currentLineIndex":r["value"]["index"].as_i64().unwrap_or(1),"wordScanProgress":0.5});
                self.poll();
                self.dirty = true;
                json!({"success":true})
            }
            "state" => {
                self.poll_media(true);

                self.todo_now = todos::Now::local();
                let t = &self.snapshot["track"];
                let mut module_versions=dotisle_module_api::versions();module_versions["core"]=json!(DISPLAY_VERSION);
                let mut state = json!({"success":true,"version":DISPLAY_VERSION,"bundleVersion":lyric_backend::updates::installed_version(),"settings":self.settings,"moduleManagement":self.module_updates.state,"moduleVersions":module_versions,"moduleErrors":dotisle_module_api::initialization_errors(),"moduleReady":dotisle_module_api::initialization_errors().as_object().is_some_and(|m|m.is_empty()),"softwareUpdate":self.updates.state,"updateChannel":self.updates.channel(),"updateSource":self.updates.source(),"settingsDark":match self.settings["SettingsTheme"].as_str().unwrap_or("System"){"Dark"=>true,"Light"=>false,_=>theme_accent::system_dark()},"dataDirectory":self.data.to_string_lossy(),"musicPreview":self.music_preview(),"activeSource":self.snapshot["activeSource"],"nativeStatus":self.snapshot["nativeStatus"],"title":t["title"],"artist":t["artist"],"songId":t["songId"],"player":t["sourceApp"],"position":self.snapshot["positionSeconds"],"duration":t["durationSeconds"],"timeline":self.snapshot["clockStatus"],"lyricSource":self.snapshot["lyricSource"],"isPlaying":self.snapshot["isPlaying"],"canSeek":self.snapshot["canSeek"],"seekStatus":self.snapshot["seekStatus"],"neteaseAttention":lyric_backend::netease_control::attention_diagnostics(),"mediaCommand":self.snapshot["mediaCommand"],"expanded":self.expanded,"islandEnabled":!self.user_hidden,"islandVisible":self.opacity>0.001&&!self.island_suppressed(),"processId":std::process::id(),"windowLevel":unsafe{window_level::snapshot(self.visual_hwnd,self.hwnd)},"rendererGeneration":self.renderer_generation,"renderFrames":self.render_frames,"renderer":"Vello Hybrid 0.2 / wgpu 29","lastError":self.error,"notificationState":self.notification_state,"notificationVisible":self.banner.visible()||self.top_popup.notice_visible(),"notificationGeometry":self.notification_geometry(),"osdVisible":self.osd_banner.visible()||self.bottom_osd.visible()||self.top_popup.osd_visible(),"bottomOsdVisible":self.bottom_osd.visible(),"systemState":self.osd.status(),"todos":self.todos.list(&self.todo_now),"todoError":self.todos.error,"today":self.todo_now.date,"now":self.todo_now.time,"pendingPage":self.pending_page,"pendingRequestId":self.pending_request,"pendingCenterAction":self.pending_center_action,"centerFrontend":if self.base.join("LyricIsland.Center.exe").is_file(){"go"}else{"missing"},"islandGeometry":{"mini":self.mini(),"capsule":self.layout.capsule,"card":self.layout.card,"satellite":!self.mini()&&self.separated_satellite(),"horizontalGestures":self.flag("SwipeActivities",true)},"compactTargetWidth":self.compact_size.width_target,"compactWidth":self.compact_size.width,"compactHeight":self.compact_size.height,"compactSecondary":self.compact_secondary,"timers":self.timers.list(),"timerError":self.timers.error,"screenTime":self.screen_time.snapshot(),"weather":self.shared_widget_data.value["island-weather"],"weatherCity":self.weather_city(),"focusStats":self.shared_widget_data.value["focusStats"],"capsuleAlertVisible":self.alerts.visible()||self.top_popup.alert_visible(),"systemMetrics":self.widget_metrics.value,"activeComponent":self.selected,"components":self.components,"notificationHistory":self.history.list(),"historyError":self.history.error,"quickHotkey":self.settings["QuickReminderHotkey"],"pendingAction":self.pending_action,"sessionLocked":self.session_locked,"focusResume":self.focus_resume.as_ref().map(|r|json!({"generation":r.generation,"ids":r.ids,"prompted":r.prompted})),"templates":self.templates.list(),"workflowTemplateError":self.templates.error,"appRules":self.rules.list(&self.todo_now.date),"appRuleError":self.rules.error,"foreground":{"path":self.foreground.path,"name":self.foreground.name,"unreadable":self.foreground.unreadable},"lockWatch":true});
                let mut widget_data = json!({});
                state["desktopWidgets"] = json!([]);
                state["overviewWidgets"] = json!([]);
                state["desktopWidgetError"] = Value::Null;
                if let Some(widgets) = &self.widgets {
                    state["desktopWidgets"] = widgets.desktop.list();
                    state["overviewWidgets"] = widgets.overview.list();
                    state["desktopWidgetError"] = json!(widgets.desktop.error);
                    widget_data = widgets.data.value.as_object().cloned().map(Value::Object).unwrap_or_else(|| json!({}));
                    if let Some(shared) = self.shared_widget_data.value.as_object() {
                        widget_data.as_object_mut().unwrap().extend(shared.clone());
                    }
                }
                state["widgetData"] = widget_data;
                state["notificationContent"]=self.banner.notice.as_ref().map(|n|json!({"appId":n.app_id,"titleCharacters":n.title.chars().count(),"bodyCharacters":n.body.chars().count(),"iconBytes":n.icon.as_ref().map_or(0,Vec::len)})).unwrap_or(Value::Null);
                if std::env::var("LYRICISLAND_TEST_PIPE").is_ok_and(|p| p.starts_with("LyricIsland.Settings.test.")) {
                    state["testMessageAlert"]=json!(self.alerts.active.as_ref().filter(|a|a.key.starts_with("message:")).map(|a|json!({"title":a.title,"detail":a.detail,"trailing":a.trailing})));
                    let (shape, radius) = self.shape();
                    state["testShapeRect"] = json!({"rect":shape,"radius":radius});
                    state["testTaskbarMode"] = json!(self.taskbar_mode());
                    state["testTaskbarTransparent"] = json!(self.settings["TaskbarStyle"].as_str().unwrap_or("Transparent") != "Pill");
                    if let Some(p) = self.last_taskbar_probe {
                        state["testTaskbarProbe"] = json!({
                            "hwnd": p.hwnd,
                            "left": p.taskbar.left,
                            "top": p.taskbar.top,
                            "right": p.taskbar.right,
                            "bottom": p.taskbar.bottom,
                            "centered": p.centered
                        });
                    }
                    let g = self.music_geometry();
                    let abs = |r: Rect| {
                        let c = self.layout.card;
                        Rect::new(c.x + r.x, c.y + r.y, r.w, r.h)
                    };
                    let card = self.layout.card;
                    let centre = |r: Rect| (card.x + r.x + r.w / 2., card.y + r.y + r.h / 2.);
                    let (progress_x, progress_y) = centre(g.progress_hit);
                    let (volume_x, volume_y) = centre(g.volume_hit);
                    let a1_panel = self.a1_panel_shell();
                    let footer = if a1_panel && self.panel.as_ref().is_some_and(|p| p.kind == 2) {
                        layout::a1_todo_footer(card.w, card.h)
                    } else {
                        layout::todo_footer(card.w, card.h)
                    };
                    let (footer_x, footer_y) = centre(footer);
                    let close = if a1_panel { layout::a1_close(card.w) } else { layout::activity_close(card.w) };
                    let (close_x, close_y) = centre(close);
                    state["testInteraction"] = json!({
                        "hwnd": self.hwnd.0 as i64,
                        "visualHwnd": self.visual_hwnd.0 as i64,
                        "dpi": unsafe { GetDpiForWindow(self.hwnd) }.max(96),
                        "shape": shape,
                        "card": self.layout.card,
                        "volumeRail": abs(g.volume_rail),
                        "volumeHit": abs(g.volume_hit),
                        "progressHit": abs(g.progress_hit),
                        "pause": g.buttons.iter().find(|(id, _)| *id == 4).map(|(_, r)| abs(*r)),
                        "hover": self.hover,
                        "pressed": self.pressed,
                        "expanded": self.expanded,
                        "switching": self.switching,
                        "slideOffset": self.slide.value,
                        "cardActionsReady": self.card_actions_ready(),
                        "hitProbes": {
                            "musicProgress": self.hit(progress_x, progress_y),
                            "musicVolume": self.hit(volume_x, volume_y),
                            "todoFooter": self.hit(footer_x, footer_y),
                            "activityClose": self.hit(close_x, close_y),
                        },
                        "selected": self.selected,
                        "held": self.held,
                        "cursorInside": self.cursor_inside,
                        "leaveGrace": self.leave_at.is_some(),
                        "volume": self.volume.level,
                        "volumeMuted": self.volume.muted,
                        "volumeDragging": self.volume_dragging,
                        "seeking": self.seeking,
                        "timerCount": self.timers.items.len(),
                        "todoCount": self.todos.items.len(),
                        "pendingPage": self.pending_page,
                        "pendingCenterAction": self.pending_center_action
                    });
                }
                state["islandWindowPresent"] = json!(self.opacity > 0.001);
                state["idleClickThrough"] = json!(self.input_region == Some([0; 10]));
                state["verificationAlertVisible"] = json!(self.alerts.visible() && self.alerts.active.as_ref().is_some_and(|a|a.code.is_some()));
                state["verificationCodeLength"] = json!(self.alerts.active.as_ref().and_then(|a|a.code.as_ref()).map(String::len));
                state["residentIdle"] = json!(self.resident_idle());
                if let Some(practice) = &self.practice { state["gesturePractice"] = practice.state(); }
                if self.selected == resident::ID {
                    let view = &self.resident.view;
                    state["residentContent"] = json!({"page":view.page.name(),"text":view.label,"battery":view.battery,
                        "expandedDeviceRows":view.devices.len(),"extraDevices":view.more_devices});
                }
                state["backgroundOpacity"] = json!(self.opacity_fraction());
                state["displays"] = displays::list_json();
                state["plugins"] = self.plugins.state.clone();
                state["taskbarSuppressed"] = json!(self.taskbar_suppressed);
                state["fullscreenSuppressed"] = json!(self.fullscreen_suppressed);
                state["foregroundFullscreen"] = json!(self.foreground_fullscreen);
                if self.foreground_fullscreen {
                    state["fullscreenDisplayId"] = json!(displays::monitor_id(self.target_monitor()));
                }
                state["reminderPlugins"] = self.reminder_plugins.state();
                let hydration = self.reminder_plugins.hydration(&self.settings["HydrationToday"], &self.todo_now.date);
                state["hydrationToday"] = json!({"drankMl":hydration.drank_ml});
                state["aiQuota"] = ai_quota::Monitor::state(self.ai_quota.as_deref(), ai_quota::Settings::from_value(&self.settings["AiQuotaMonitor"]), &self.settings["AiQuotaSources"]);
                state["aiQuota"]["activeAgents"] = json!(self.agent_view().tiles.iter().filter_map(|tile|tile.agent().map(agent_island::Agent::name)).collect::<Vec<_>>());
                state["aiQuota"]["activeRelayTiles"] = json!(self.agent_view().tiles.iter().filter_map(|tile| {
                    match &tile.kind {
                        agent_island::TileKind::Source { id, balance: true, .. } => Some(json!({"id":id,"lines":tile.wallet})),
                        _ => None,
                    }
                }).collect::<Vec<_>>());
                state["aiQuota"]["replyPending"] = json!(self.agent_view().prompt.is_some());
                state["reminderPluginVisible"] = json!(self.alerts.active.as_ref().and_then(|alert| alert.key.strip_prefix("reminder:")));
                if std::env::var("LYRICISLAND_TEST_PIPE").is_ok_and(|p| p.starts_with("LyricIsland.Settings.test."))
                    && self.alerts.banner.open {
                    let (rect, _, _) = self.alerts.banner.presentation(self.start.elapsed().as_secs_f64());
                    state["testAlertRect"] = json!(rect);
                    if let Some(alert) = self.alerts.active.as_ref() {
                        state["testAlertKey"] = json!(alert.key);
                        state["testAlertHasCode"] = json!(alert.code.is_some());
                        state["testAlertDetail"] = json!(alert.detail);
                        state["testAlertCopied"] = json!(alert.code.is_some() && alert.detail == "验证码已写入剪贴板");
                    }
                    if self.alerts.active.as_ref().is_some_and(|a| a.hydration.is_some()) {
                        if let Some(g) = capsule_alert::WaterLayout::in_card(rect) {
                            state["testWaterLayout"] = json!({"track":g.track,"record":g.record,"later":g.later});
                        }
                    }
                    if self.alerts.active.as_ref().is_some_and(|a| matches!(a.icon.as_str(), "WaterReminder" | "StandReminder")) {
                        if let Some(g) = capsule_alert::WellnessLayout::in_card(rect) {
                            state["testWellnessLayout"] = json!({"dismiss":g.dismiss});
                        }
                    }
                    if self.alerts.active.as_ref().is_some_and(|a| a.code.is_some()) {
                        let g = crate::verification_code::layout(rect, self.layout.host.w);
                        state["testVerificationLayout"] = json!({"body":g.body,"action":g.action});
                    }
                }
                if std::env::var("LYRICISLAND_TEST_PIPE").is_ok_and(|p| p.starts_with("LyricIsland.Settings.test.")) {
                    if let Some(popup) = self.top_popup.test_snapshot() {
                        state["testTopPopup"] = json!({
                            "visible": self.top_popup.visible(),
                            "hwnd": popup.hwnd,
                            "card": popup.card,
                            "radius": popup.radius,
                            "dpi": popup.dpi,
                            "opacity": popup.opacity,
                            "highContrast": popup.high_contrast,
                            "notice": popup.notice,
                            "alertKey": popup.alert_key,
                            "water": popup.water.as_ref().map(|g|json!({"track":g.track,"record":g.record,"later":g.later})),
                            "wellness": popup.wellness.as_ref().map(|g|json!({"dismiss":g.dismiss})),
                            "wmDown": popup.wm_down,
                        });
                    }
                    state["testTopPopupInput"] = json!({"wmDown": top_popup::down_count()});
                }
                state["rendererLoaded"] = json!(self.renderer.is_some());
                state["pluginError"] = json!(self.plugins.error);
                state["systemAccent"] = json!(theme_accent::system_accent());
                state["artworkSeed"] = json!(self.renderer.as_ref().and_then(Renderer::artwork_seed));
                state
            }
            "updateTestPrepare"
                if std::env::var("LYRICISLAND_TEST_PIPE")
                    .is_ok_and(|p| p.starts_with("LyricIsland.Settings.test.")) =>
            {
                self.updates.nonce = "integration-test-nonce".into();
                self.updates.job = "integration-test-job".into();
                self.updates.action.clear();
                self.updates.release = json!({"newer":true,"version":DISPLAY_VERSION});
                self.updates.state = json!({"phase":"downloading","seq":0});
                self.refresh_components();
                json!({"success":true,"nonce":self.updates.nonce,"jobId":self.updates.job})
            }
            "showUpdate" => {
                self.update_card_deleted = false;
                self.refresh_components();
                if self.updates.selectable() {
                    self.select_component("update", 1);
                    self.held = true;
                    self.retarget(true);
                    self.user_hidden = false;
                    self.hidden_mini = false;
                    self.fade(1.);
                    json!({"success":true})
                } else {
                    json!({"success":false,"message":"当前没有更新任务，请先检查更新。"})
                }
            }
            "openInstaller" => {
                match std::process::Command::new(self.base.join("DotIsle.Setup.exe"))
                    .arg(format!("/MIGRATEDATA={}", self.data.display()))
                    .spawn()
                {
                    Ok(_) => json!({"success":true}),
                    Err(e) => json!({"success":false,"message":e.to_string()}),
                }
            }
            "gesturePractice" => self.practice_request(&r["value"]),
            "updateSource" => {
                match self.updates.set_source(r["value"].as_str().unwrap_or("")) {
                    Ok(()) => json!({"success":true,"message":"已切换更新源"}),
                    Err(e) => json!({"success":false,"message":e}),
                }
            }
            "updateChannel" => {
                match self.updates.set_channel(r["value"].as_str().unwrap_or("")) {
                    Ok(()) => json!({"success":true,"message":"已切换更新渠道"}),
                    Err(e) => json!({"success":false,"message":e}),
                }
            }
            "checkUpdate" => {
                self.updates.check(true);
                json!({"success":true,"message":"正在检查更新…"})
            }
            "playbackProgressPreview" => {
                let value = &r["value"];
                let width = value["width"].as_u64().unwrap_or(360).clamp(80, 1200) as u32;
                let bar = dotisle_render::progress::BarStyle::from_setting(value["bar"].as_str().unwrap_or("Normal"));
                let thumb = if value["thumbOn"].as_bool() == Some(true) {
                    dotisle_render::progress::ThumbStyle::from_setting(value["thumb"].as_str().unwrap_or("Pill"))
                } else { dotisle_render::progress::ThumbStyle::None };
                let ink = value["ink"].as_u64().unwrap_or(0x28486a) as u32 & 0xffffff;
                let rail = value["rail"].as_u64().unwrap_or(0xc5ceda) as u32 & 0xffffff;
                match self.ensure_renderer().and_then(|_| self.renderer.as_ref().unwrap().capture_progress_frame(
                    width, bar, thumb, value["glow"].as_bool() == Some(true), value["spin"].as_bool() == Some(true),
                    value["animate"].as_bool() != Some(false), ink, rail)) {
                    Ok(png) => json!({"success":true,"png":base64::engine::general_purpose::STANDARD.encode(png)}),
                    Err(error) => json!({"success":false,"message":error.to_string()}),
                }
            },
            "islandPreview" => match self.island_preview(&r["value"]) {
                Ok(preview) => preview,
                Err(message) => json!({"success":false,"message":message}),
            },
            "musicLayoutPreview" => match self.music_layout_preview(&r["value"]) {
                Ok(preview) => preview,
                Err(message) => json!({"success":false,"message":message}),
            },
            "updateReview" => match self.updates.review() {
                Ok(review) => review,
                Err(message) => json!({"success":false,"message":message}),
            },
            "neteaseEnableSilent" => {
                self.enable_netease_silent();
                json!({"success":true,"message":"已显示网易云自动连接状态。"})
            }
            "updateDownload" | "installUpdate" => {
                let pipe = std::env::var("LYRICISLAND_TEST_PIPE")
                    .unwrap_or_else(|_| "LyricIsland.Native.Settings.v1".into());
                match self.updates.begin(&self.base, &self.data, &pipe, &r["value"]) {
                    Ok(()) => {
                        self.update_card_deleted = false;
                        if self.selected != "update" {
                            self.update_return = self.selected.clone();
                        }
                        self.refresh_components();
                        self.select_component("update", 1);
                        self.held = true;
                        self.retarget(true);
                        self.user_hidden = false;
                        self.hidden_mini = false;
                        self.fade(1.);
                        json!({"success":true,"message":"开始下载；校验后等待你确认安装。"})
                    }
                    Err(e) => json!({"success":false,"message":e}),
                }
            }
            "updateApply" => {
                if !self.updates.ask_apply() {
                    json!({"success":false,"message":"更新尚未就绪"})
                } else {
                    self.export_update_appearance();
                    json!({"success":true})
                }
            }
            "updateCancel" => match self.updates.cancel() {
                Ok(()) => json!({"success":true}),
                Err(e) => json!({"success":false,"message":e}),
            },
            "updateUnskip" => {
                self.updates.unskip();
                self.dirty = true;
                json!({"success":true,"message":"已恢复此次更新提醒"})
            }
            "updateProgress" => match self.updates.progress(&r["value"]) {
                Ok(reply) => {
                    if matches!(self.updates.phase(), "cancelled" | "failed" | "completed") {
                        self.held = false;
                        self.update_until = Some(Instant::now() + Duration::from_secs(5));
                    }
                    self.dirty = true;
                    reply
                }
                Err(e) => json!({"success":false,"message":e}),
            },
            "deviceSoundPreview" => {
                match sound::preview(&self.settings, "Device", r["value"]["kind"].as_str()) {
                    Ok(()) => json!({"success":true}),
                    Err(e) => json!({"success":false,"message":e}),
                }
            }
            "devicePreview" => {
                let kind = match r["value"]["kind"].as_str().unwrap_or("usb") {
                    "phone" => devices::Kind::Phone,
                    "volume" => devices::Kind::Volume,
                    "headphones" => devices::Kind::Headphones,
                    "speaker" => devices::Kind::Speaker,
                    "gamepad" => devices::Kind::Gamepad,
                    "mouse" => devices::Kind::Mouse,
                    "keyboard" => devices::Kind::Keyboard,
                    _ => devices::Kind::Usb,
                };
                let connected = r["value"]["connected"].as_bool().unwrap_or(true);
                let label = match kind {
                    devices::Kind::Phone => "手机 · 示例设备",
                    devices::Kind::Volume => "移动磁盘 · 示例设备",
                    devices::Kind::Headphones => "耳机 · 示例设备",
                    devices::Kind::Speaker => "音响 · 示例设备",
                    devices::Kind::Gamepad => "手柄 · 示例设备",
                    devices::Kind::Mouse => "鼠标 · 示例设备",
                    devices::Kind::Keyboard => "键盘 · 示例设备",
                    devices::Kind::Usb => "U 盘 · 示例设备",
                };
                let e = devices::Event::new("preview".into(), kind, connected, label.into());
                self.enqueue_device(&e);
                json!({"success":true})
            }
            "osdPreview" => {
                let kind = match r["value"]["kind"].as_str().unwrap_or("caps") {
                    "num" => osd::Kind::Num,
                    "mic" => osd::Kind::Mic,
                    "touchpad" => osd::Kind::Touchpad,
                    _ => osd::Kind::Caps,
                };
                let on = r["value"]["on"].as_bool().unwrap_or(true);
                self.show_osd(osd::Hint { kind, on }, true);
                json!({"success":true})
            }
            "testAlertPreview"
                if std::env::var("LYRICISLAND_TEST_PIPE")
                    .is_ok_and(|p| p.starts_with("LyricIsland.Settings.test.")) =>
            {
                use capsule_alert::Alert;
                let kind = r["value"]["kind"].as_str().unwrap_or("hydration");
                let alert = match kind {
                    "hydration" => Alert::wellness(reminder_plugins::Kind::Water).with_hydration(
                        reminder_plugins::Hydration { goal_ml: 2000, serving_ml: 250, drank_ml: 750 },
                    ),
                    "stand" => Alert::wellness(reminder_plugins::Kind::Stand),
                    "weather" => {
                        let mut a = Alert::new("weather:preview".into(), "Rain", "上海 · 即将降雨".into(),
                            "15:40–16:20 · 小时预报".into());
                        a.trailing = "16°C".into(); a.width = 440.; a.height = 104.; a
                    }
                    "device" => Alert::device("preview-buds", "Headphones", "AirPods Pro", true, Some(92), false),
                    "device-low" => Alert::device("preview-mouse", "Mouse", "MX Master 3S", true, Some(12), true),
                    "otp" => Alert::verification("preview-mail", "阿里云 邮箱验证码", "849206".into()),
                    "otp-copied" => {
                        let mut a = Alert::verification("preview-mail-copied", "阿里云 邮箱验证码", "849206".into());
                        a.detail = "验证码已写入剪贴板".into(); a
                    }
                    "message" => Alert::message("WeChat", "微信", None),
                    "quota" => Alert::quota("preview", "Command Code", [Some(12.), None], [20, 10]),
                    "relay" => Alert::relay_balance("preview", "New API 中转站",
                        ai_quota::RelayBalance { amount: 0.72, currency: ai_quota::RelayUnit::Usd, key: true }),
                    _ => return json!({"success":false,"message":"unknown test alert kind"}),
                };
                self.alerts.enqueue(alert);
                json!({"success":true})
            }
            "mailOtp" => {
                if self.demo || self.session_locked || self.practice.is_some() || self.island_suppressed()
                    || !self.flag("MailExtensionEnabled", true) || !self.flag("VerificationCodeEnabled", true)
                    || self.flag("PauseNotifications", false) {
                    return json!({"success":true,"shown":false});
                }
                let Some(code) = r["value"]["sealed"].as_str().and_then(mail_otp::decode_code) else {
                    return json!({"success":true,"shown":false});
                };
                if !self.wake_for_transient_notice() { return json!({"success":true,"shown":false}); }
                let alert = capsule_alert::Alert::verification("imap", "邮箱验证码", code);
                if !self.taskbar_mode() && self.alerts.visible() {
                    let (r, rad) = self.shape();
                    let now=self.start.elapsed().as_secs_f64();
                    if self.alerts.preempt_or_enqueue(alert,r,rad,self.layout.host.w,self.layout.capsule.y,now,self.flag("Animation",true)) {
                        self.hide_at=None;self.fade(1.);self.dirty=true;
                    }
                } else { self.alerts.enqueue(alert); }
                json!({"success":true,"shown":true})
            }
            "aiQuotaSourceAdd" => {
                let Ok(row) = serde_json::from_value::<ai_quota::sources::Profile>(r["value"].clone()) else {
                    return json!({"success":false,"message":"额度来源配置无效"});
                };
                let mut next=ai_quota::profiles(&self.settings["AiQuotaSources"]);
                if !row.valid() || next.len()>=16 || next.iter().any(|p|p.id==row.id) {
                    return json!({"success":false,"message":"渠道未接入、站点地址无效，或已达到 16 个配置上限"});
                }
                let id = row.id.clone();
                next.push(row);
                let old=std::mem::replace(&mut self.settings["AiQuotaSources"],json!(next));
                if let Err(message)=self.save(){self.settings["AiQuotaSources"]=old;return json!({"success":false,"message":message});}
                if let Some(monitor) = &mut self.ai_quota { monitor.source_changed(&id, true); }
                json!({"success":true,"message":"额度来源已添加"})
            }
            "aiQuotaSourceTrigger" => {
                let Some(trigger) = r["value"].get("agent") else {
                    return json!({"success":false,"message":"缺少余额检测方式"});
                };
                let Ok(agent) = serde_json::from_value::<Option<agent_island::Agent>>(trigger.clone()) else {
                    return json!({"success":false,"message":"不支持该 Agent"});
                };
                let id=r["value"]["id"].as_str().unwrap_or("");
                let mut next=ai_quota::profiles(&self.settings["AiQuotaSources"]);
                let Some(row)=next.iter_mut().find(|row|row.id==id && row.supports_agent()) else {
                    return json!({"success":false,"message":"找不到可绑定 Agent 的额度来源"});
                };
                if row.agent != agent {
                    row.agent=agent;
                    let old=std::mem::replace(&mut self.settings["AiQuotaSources"],json!(next));
                    if let Err(message)=self.save(){self.settings["AiQuotaSources"]=old;return json!({"success":false,"message":message});}
                    if let Some(monitor) = &mut self.ai_quota { monitor.source_changed(id, true); }
                    self.cancel_quota_notice(id);
                }
                json!({"success":true,"message":"余额检测方式已保存"})
            }
            "aiQuotaSourceRemove" => {
                let mut next=ai_quota::profiles(&self.settings["AiQuotaSources"]);
                let id=r["value"]["id"].as_str().unwrap_or("");
                let Some(index)=next.iter().position(|row|row.id==id) else {return json!({"success":false,"message":"找不到额度来源"});};
                let row=next.remove(index);
                let old=std::mem::replace(&mut self.settings["AiQuotaSources"],json!(next));
                if let Err(message)=self.save(){self.settings["AiQuotaSources"]=old;return json!({"success":false,"message":message});}
                let _=std::fs::remove_file(self.data.join("ai-quota").join(format!("{}.dpapi",row.id)));
                if let Some(monitor) = &mut self.ai_quota { monitor.source_changed(&row.id, false); }
                self.cancel_quota_notice(&row.id);
                json!({"success":true,"message":"额度来源已移除"})
            }
            "aiQuotaRefresh" => {
                if ai_quota::Settings::from_value(&self.settings["AiQuotaMonitor"]).enabled {
                    self.ai_quota.get_or_insert_with(Box::default).refresh_soon();
                }
                json!({"success":true})
            }
            "aiQuotaConfigure" => {
                let previous = ai_quota::Settings::from_value(&self.settings["AiQuotaMonitor"]);
                let Ok(mut next) = serde_json::from_value::<ai_quota::Settings>(r["value"].clone()) else {
                    return json!({"success":false,"message":"额度提醒设置无效"});
                };
                if !next.valid() { return json!({"success":false,"message":"阈值应在 0–100% 之间"}); }
                // Clients built before the currency setting must not change an existing preference.
                if r["value"].get("relayCurrency").is_none() { next.relay_unit = previous.relay_unit; }
                if r["value"].get("codex").is_none() { next.codex = previous.codex; }
                if r["value"].get("claude").is_none() { next.claude = previous.claude; }
                if r["value"].get("antigravity").is_none() { next.antigravity = previous.antigravity; }
                if r["value"].get("codexQuestions").is_none() { next.codex_questions = previous.codex_questions; }
                if previous == next { return json!({"success":true,"message":"额度提醒设置已保存"}); }
                let old = std::mem::replace(&mut self.settings["AiQuotaMonitor"], json!(next));
                if let Err(message) = self.save() {
                    self.settings["AiQuotaMonitor"] = old;
                    return json!({"success":false,"message":message});
                }
                if previous.enabled && !next.enabled {
                    self.ai_quota = None;
                    self.cancel_extension_alerts("quota:");
                    if let Err(error) = self.tick_agents(false, next, false, &[]) {
                        self.error = Some(error.to_string());
                    }
                } else if let Some(monitor) = &mut self.ai_quota {
                    monitor.local_changed(previous, next);
                    if (previous.five_hour, previous.weekly) != (next.five_hour, next.weekly) {
                        monitor.reset_quota_thresholds();
                    }
                    for (id, was, on) in [("codex-local", previous.codex, next.codex), ("claude-local", previous.claude, next.claude),
                                          ("antigravity-local", previous.antigravity, next.antigravity)] {
                        if was && !on { self.cancel_quota_notice(id); }
                    }
                    if (previous.five_hour, previous.weekly) != (next.five_hour, next.weekly) {
                        self.cancel_extension_alerts("quota:");
                    }
                    if previous.relay_unit != next.relay_unit {
                        self.cancel_extension_alerts("quota:balance:");
                    }
                }
                json!({"success":true,"message":"额度提醒设置已保存"})
            }
            "hydrationRecord" => match self.record_hydration() {
                Ok(p) => json!({"success":true,"hydrationToday":{"drankMl":p.drank_ml},"message":format!("已记录 {} mL",p.serving_ml)}),
                Err(message) => json!({"success":false,"message":message}),
            },
            "extensionSetEnabled" => {
                let Some(enabled) = r["value"]["enabled"].as_bool() else {
                    return json!({"success":false,"message":"启用状态无效"});
                };
                match r["value"]["id"].as_str().unwrap_or_default() {
                    "quota" => {
                        let mut settings = ai_quota::Settings::from_value(&self.settings["AiQuotaMonitor"]);
                        settings.enabled = enabled;
                        self.request(json!({"version":1,"command":"aiQuotaConfigure","value":settings}))
                    }
                    "mail" => self.request(json!({"version":1,"command":"update","value":{"key":"MailExtensionEnabled","value":enabled}})),
                    "widgets" => self.request(json!({"version":1,"command":"update","value":{"key":"WidgetSystemEnabled","value":enabled}})),
                    id => {
                        let Some(kind) = reminder_plugins::Kind::ALL.into_iter().find(|kind| kind.id() == id) else {
                            return json!({"success":false,"message":"扩展不存在"});
                        };
                        let next = self.reminder_plugins.proposed_enable(kind, enabled);
                        self.save_reminder_plugin(kind, next)
                    }
                }
            }
            "reminderPluginConfigure" => {
                let (kind, next) = match self.reminder_plugins.proposed(&r["value"]) {
                    Ok(v) => v,
                    Err(message) => return json!({"success":false,"message":message}),
                };
                self.save_reminder_plugin(kind, next)
            }
            "pluginInstall" | "pluginEnable" | "pluginRemove" => {
                let result=match r["command"].as_str().unwrap_or(""){
                    "pluginInstall"=>self.plugins.install(Path::new(r["value"]["path"].as_str().unwrap_or(""))),
                    "pluginEnable"=>r["value"]["enabled"].as_bool().ok_or("缺少启用状态".to_string()).and_then(|enabled|self.plugins.change(r["value"]["id"].as_str().unwrap_or(""),Some(enabled))),
                    _=>self.plugins.change(r["value"]["id"].as_str().unwrap_or(""),None),
                };self.refresh_components();self.dirty=true;match result{Ok(())=>json!({"success":true,"plugins":self.plugins.state}),Err(e)=>json!({"success":false,"message":e})}
            }
            "widgetLaunch" | "widgetAdd" | "widgetUpdate" | "widgetRemove" | "overviewWidgetSet" | "overviewWidgetRemove" => {
                let Some(widgets) = &mut self.widgets else {
                    return json!({"success":false,"message":"小组件系统已关闭"});
                };
                let reply = widgets.request(command, &r["value"]);
                if command == "widgetAdd" && reply["success"] == true {
                    self.ensure_widget_host();
                }
                reply
            }
            "timerCreate" => {
                let mut value = r["value"].clone();
                if value["mode"] == "pomodoro" && value.get("countUp").is_none() {
                    value["countUp"] = json!(self.flag("FocusCountUp", false));
                }
                if value["name"].as_str().is_none_or(|s| s.trim().is_empty()) {
                    if let Some(title) = value["todoId"]
                        .as_str()
                        .and_then(|id| self.todos.items.iter().find(|t| t.id == id))
                        .map(|t| t.title.clone())
                    {
                        value["name"] = json!(title);
                    }
                }
                match self.timers.create(&value) {
                    Ok(id) => {
                        self.refresh_components();
                        self.select_component(&format!("timer:{id}"), 1);
                        self.user_hidden = false;
                        self.hidden_mini = false;
                        self.hide_at = None;
                        self.fade(1.);
                        self.held = true;
                        self.retarget(true);
                        json!({"success":true,"id":id})
                    }
                    Err(e) => json!({"success":false,"message":e}),
                }
            }
            "timerWorkflowEdit" => match self.timers.edit_workflow(&r["value"]) {
                Ok(()) => {
                    self.refresh_components();
                    self.compact_key.clear();
                    self.dirty = true;
                    json!({"success":true,"timers":self.timers.list()})
                }
                Err(message) => json!({"success":false,"message":message}),
            },
            "timerAction" => {
                let id = r["value"]["id"].as_str().unwrap_or("");
                let action = r["value"]["action"].as_str().unwrap_or("");
                let result = if action == "direction" {
                    r["value"]["countUp"]
                        .as_bool()
                        .ok_or_else(|| "计时方向无效".to_owned())
                        .and_then(|up| {
                            self.timers
                                .set_direction(id, up, r["value"]["revision"].as_u64())
                        })
                } else {
                    self.timers.act(id, action, r["value"]["revision"].as_u64())
                };
                match result {
                    Ok(()) => {
                        self.refresh_components();
                        self.compact_key.clear();
                        json!({"success":true,"timers":self.timers.list()})
                    }
                    Err(e) => json!({"success":false,"message":e}),
                }
            }
            "quickReminderPreview" => {
                let text = r["value"]["text"].as_str().unwrap_or("").to_owned();
                self.quick_preview(&text)
            }
            "quickReminderCommit" => {
                let token = r["value"]["previewToken"].as_str().unwrap_or("");
                let request = r["value"]["clientRequestId"].as_str().unwrap_or("");
                self.quick_commit(token, request)
            }
            "pendingActionSeen" => {
                self.pending_action = None;
                json!({"success":true})
            }
            "focusResume" => {
                let ids = r["value"]["ids"]
                    .as_array()
                    .map(|a| {
                        a.iter()
                            .filter_map(|v| v.as_str().map(str::to_owned))
                            .collect::<Vec<_>>()
                    })
                    .unwrap_or_default();
                let generation = r["value"]["generation"].as_u64().unwrap_or(0);
                if !self.flag("FocusPauseOnLock", false) {
                    return json!({"success":false,"message":"锁屏暂停专注已关闭"});
                }
                match self.timers.resume_focus(&ids, generation) {
                    Ok(resumed) => {
                        if let Some(f) = &mut self.focus_resume {
                            f.ids.retain(|id| !resumed.contains(id));
                        }
                        if self.focus_resume.as_ref().is_some_and(|f| f.ids.is_empty()) {
                            self.focus_resume = None;
                        }
                        self.refresh_components();
                        json!({"success":true,"timers":self.timers.list(),"resumed":resumed})
                    }
                    Err(e) => json!({"success":false,"message":e}),
                }
            }
            "focusResumeDismiss" => {
                self.focus_resume = None;
                json!({"success":true})
            }
            "workflowTemplateSave" => match self.templates.save(&r["value"]) {
                Ok(id) => json!({"success":true,"id":id,"templates":self.templates.list()}),
                Err(e) => json!({"success":false,"message":e}),
            },
            "workflowTemplateDelete" => {
                match self.templates.delete(r["value"].as_str().unwrap_or("")) {
                    Ok(()) => json!({"success":true,"templates":self.templates.list()}),
                    Err(e) => json!({"success":false,"message":e}),
                }
            }
            "appRuleSave" => {
                self.todo_now = todos::Now::local();
                let today = self.todo_now.date.clone();
                match self.rules.save(
                    &r["value"],
                    &today,
                    self.foreground.path.as_deref(),
                    self.foreground.segment,
                ) {
                    Ok(id) => json!({"success":true,"id":id,"rules":self.rules.list(&today)}),
                    Err(e) => json!({"success":false,"message":e}),
                }
            }
            "appRuleAction" => {
                self.todo_now = todos::Now::local();
                let today = self.todo_now.date.clone();
                let id = r["value"]["id"].as_str().unwrap_or("").to_owned();
                let action = r["value"]["action"].as_str().unwrap_or("").to_owned();
                match self
                    .rules
                    .action(&id, &action, r["value"]["revision"].as_u64(), &today)
                {
                    Ok(()) => {
                        if action == "delete" {
                            let key = format!("rule:{id}");
                            self.queue
                                .retain(|e| e.todo.as_deref() != Some(key.as_str()));
                        }
                        json!({"success":true,"rules":self.rules.list(&today)})
                    }
                    Err(e) => json!({"success":false,"message":e}),
                }
            }
            "appRuleClearUsage" => match self.rules.clear_usage() {
                Ok(()) => json!({"success":true,"rules":self.rules.list(&self.todo_now.date)}),
                Err(e) => json!({"success":false,"message":e}),
            },
            "foregroundInfo" => {
                json!({"success":true,"path":self.foreground.path,"name":self.foreground.name,"unreadable":self.foreground.unreadable,"segment":self.foreground.segment})
            }
            "islandSelect" => {
                self.refresh_components();
                let id = r["value"].as_str().unwrap_or("");
                if !self.components.iter().any(|c| c == id) {
                    json!({"success":false,"message":"组件不存在"})
                } else {
                    self.select_component(id, 1);
                    self.user_hidden = false;
                    self.hidden_mini = false;
                    self.fade(1.);
                    json!({"success":true})
                }
            }
            "islandCycle" => {
                self.cycle_component(if r["value"] == json!(-1) { -1 } else { 1 });
                json!({"success":true})
            }
            "todos" => {
                json!({"success":true,"todos":self.todos.list(&self.todo_now),"today":self.todo_now.date,"message":self.todos.error})
            }
            "todoSave" => {
                if self.demo {
                    return json!({"success":true,"id":"demo"});
                }
                self.todo_now = todos::Now::local();
                match self.todos.save(&r["value"]) {
                    Ok(id) => {
                        json!({"success":true,"id":id,"todos":self.todos.list(&self.todo_now),"message":"已保存待办"})
                    }
                    Err(e) => json!({"success":false,"message":e}),
                }
            }
            "todoComplete" => {
                if self.demo {
                    return json!({"success":true});
                }
                let id = r["value"]["id"].as_str().unwrap_or("").to_owned();
                let done = r["value"]["completed"].as_bool().unwrap_or(true);
                self.todo_now = todos::Now::local();
                match self.todos.complete(&id, done, &self.todo_now) {
                    Ok(()) => {
                        if done {
                            self.cancel_todo(&id);
                        }
                        json!({"success":true,"todos":self.todos.list(&self.todo_now),"message":if done{"已完成"}else{"已恢复待办"}})
                    }
                    Err(e) => json!({"success":false,"message":e}),
                }
            }
            "todoSnooze" => {
                if self.demo {
                    return json!({"success":true});
                }
                let id = r["value"]["id"].as_str().unwrap_or("").to_owned();
                let minutes = r["value"]["minutes"].as_u64().unwrap_or(0) as u32;
                self.todo_now = todos::Now::local();
                match self.todos.snooze(&id, minutes, &self.todo_now) {
                    Ok(()) => {
                        self.cancel_todo(&id);
                        json!({"success":true,"todos":self.todos.list(&self.todo_now),"message":if minutes>=60{"已推迟 1 小时后提醒"}else{"已推迟 10 分钟后提醒"}})
                    }
                    Err(e) => json!({"success":false,"message":e}),
                }
            }
            "todoDelete" => {
                if self.demo {
                    return json!({"success":true});
                }
                let id = r["value"]["id"].as_str().unwrap_or("").to_owned();
                match self.todos.delete(&id) {
                    Ok(()) => {
                        self.cancel_todo(&id);
                        json!({"success":true,"todos":self.todos.list(&self.todo_now),"message":"已删除"})
                    }
                    Err(e) => json!({"success":false,"message":e}),
                }
            }
            "notificationSourceIcon" => {
                let value = &r["value"];
                let id = value["id"].as_str().unwrap_or_default();
                let Some(event) = self.history.items.iter().find(|e| e.id == id && e.kind == "notice") else {
                    return json!({"success":true,"pending":false});
                };
                let size = app_icon::pixels(value["pixels"].as_f64().unwrap_or(64.));
                let source = event.source_id.as_deref().unwrap_or(&event.app_id);
                match self.notification_icons.get(source, size) {
                    app_icon::Lookup::Ready(icon) => json!({"success":true,"png":icon.png.as_ref()}),
                    app_icon::Lookup::Pending => json!({"success":true,"pending":true}),
                    app_icon::Lookup::Missing(_) => json!({"success":true,"pending":false}),
                }
            }
            "historyClear" => {
                let kind = r["value"]["kind"].as_str().filter(|k| !k.is_empty());
                if let Some(kind) = kind {
                    if !history::kinds().contains(&kind) {
                        return json!({"success":false,"message":"未知的通知分类"});
                    }
                }
                self.history.clear(kind);
                json!({"success":true,"history":self.history.list(),"message":"已清除通知历史"})
            }
            "historyOpen" => {
                let id = r["value"].as_str().unwrap_or("");
                match self.history.items.iter().find(|e| e.id == id) {
                    Some(event) if event.kind == "notice" && !event.app_id.is_empty() => {
                        match activation::open(&event.app_id) {
                            Ok(()) => json!({"success":true,"message":"已打开来源应用"}),
                            Err(e) => json!({"success":false,"message":e}),
                        }
                    }
                    Some(_) => json!({"success":false,"message":"该记录没有可打开的来源应用"}),
                    None => json!({"success":false,"message":"通知记录不存在"}),
                }
            }
            "pageSeen" => {
                // A delayed acknowledgement must not consume a newer request.
                if r["value"]["requestId"].as_u64().is_none_or(|id|id==self.pending_request){
                    self.pending_page = None;
                    self.pending_center_action=Value::Null;
                }
                json!({"success":true})
            }
            "collectLogs" => {
                match diagnostics::collect(&self.data, self.error.as_deref(), DISPLAY_VERSION) {
                    Ok(path) => {
                        if std::env::var_os("LYRICISLAND_TEST_PIPE").is_none() {
                            diagnostics::reveal(&path);
                        }
                        json!({"success":true,"message":format!("诊断日志已生成：{}（已在资源管理器中选中）",path.file_name().map(|n|n.to_string_lossy().to_string()).unwrap_or_default()),"path":path.to_string_lossy()})
                    }
                    Err(e) => json!({"success":false,"message":format!("生成诊断日志失败：{e}")}),
                }
            }
            "soundPreview" => {
                let todo = r["value"]["todo"].as_bool().unwrap_or(false);
                match sound::preview(
                    &self.settings,
                    if todo { "Todo" } else { "Notification" },
                    r["value"]["kind"].as_str(),
                ) {
                    Ok(()) => json!({"success":true,"message":"已播放试听"}),
                    Err(e) => json!({"success":false,"message":e}),
                }
            }
            "debugSnapshot"
                if std::env::var("LYRICISLAND_TEST_PIPE")
                    .is_ok_and(|p| p.starts_with("LyricIsland.Settings.test.")) =>
            {
                if let (Some(renderer), Some(path)) = (&self.renderer, r["value"].as_str()) {
                    match renderer.snapshot(Path::new(path)) {
                        Ok(()) => {
                            let mut visual = RECT::default();
                            let mut input = RECT::default();
                            let _ = GetWindowRect(self.visual_hwnd, &mut visual);
                            let _ = GetWindowRect(self.hwnd, &mut input);
                            let scene = self.scene();
                            let geometry = self.music_geometry();
                            json!({"success":true,"shape":self.shape().0,"card":self.layout.card,
                                "capsule":self.layout.capsule,"cardTarget":self.card_width(),
                                "compactTarget":self.compact_size.width_target,"visualPx":[visual.left,visual.top,visual.right,visual.bottom],
                                "inputPx":[input.left,input.top,input.right,input.bottom],"inputRegionPx":self.input_region,
                                "dpi":renderer.dpi,"frame":self.render_frames,"expanded":self.expanded,
                                "line":scene.lyric,"translation":if self.expanded { scene.secondary } else { scene.compact_secondary },
                                "translationPresence":if self.expanded { scene.card_translation.presence }
                                    else if scene.mini { 0. } else { scene.compact_translation.presence },
                                "progressHit":geometry.progress_hit,"buttons":geometry.buttons})
                        }
                        Err(e) => json!({"success":false,"message":e.to_string()}),
                    }
                } else {
                    json!({"success":false})
                }
            }
            "expand" => {
                if self.practice.is_some() { return json!({"success":false,"message":"请按实操教程提示操作。"}); }
                if self.user_hidden && self.hidden_edge() {
                    self.reveal_hidden_edge_to_card();
                    return json!({"success":true});
                }
                if self.user_hidden {
                    self.reveal_hidden_edge();
                }
                self.user_hidden = false;
                self.hidden_mini = false;
                self.held = true;
                self.hide_at = None;
                self.missing_since = None;
                self.display_wanted = true;
                let _ = self.position();
                self.retarget(true);
                self.fade(1.);
                json!({"success":true})
            }
            "toggleVisibility" => {
                if self.practice.is_some() { return json!({"success":false,"message":"请按实操教程提示操作。"}); }
                unsafe { self.toggle_island_visibility(false); }
                json!({"success":true})
            }
            "notificationPreview" => {
                if self.flag("PauseNotifications", false) {
                    return json!({"success":false,"message":"通知已暂停，请先关闭“暂停通知”后预览"});
                }
                self.show_notice(notifications::Notice::example(&self.base), true, None, true);
                json!({"success":true,"message":"通知横幅预览"})
            }
            "toggleNotifications" => {
                if !self.flag("NotificationsEnabled", true) {
                    return self.request(json!({"version":1,"command":"update","value":{"key":"NotificationsEnabled","value":true}}));
                }
                let paused = !self.flag("PauseNotifications", false);
                self.request(json!({"version":1,"command":"update","value":{"key":"PauseNotifications","value":paused}}))
            }
            "prepareUpdateExit" => {
                if let Err(e) = self.save().and_then(|_| {
                    self.timers.persist_for_update(&self.data.join("Logs"))
                }) {
                    return json!({"success":false,"message":e});
                }

                Self::terminate_child(&mut self.center_process);
                let _ = PostMessageW(Some(self.hwnd), WM_CLOSE, WPARAM(0), LPARAM(0));
                json!({"success":true})
            }
            "restart" => {
                let result = (|| -> std::io::Result<()> {
                    let exe = std::env::current_exe()?;
                    let mut command = std::process::Command::new(exe);
                    command
                        .args([
                            "--restart-after",
                            &std::process::id().to_string(),
                            "--data-dir",
                        ])
                        .arg(&self.data);
                    if self.demo {
                        command.arg("--demo");
                    }
                    command.current_dir(&self.base).spawn()?;
                    Ok(())
                })();
                match result {
                    Ok(()) => {
                        let _ = self.save();

                        Self::terminate_child(&mut self.center_process);
                        let _ = PostMessageW(Some(self.hwnd), WM_CLOSE, WPARAM(0), LPARAM(0));
                        json!({"success":true,"message":"正在重启点屿"})
                    }
                    Err(e) => json!({"success":false,"message":format!("重启失败：{e}")}),
                }
            }
            "settings" => {
                let action=r["value"]["action"].as_str().unwrap_or("");
                let id=r["value"]["id"].as_str().unwrap_or("");
                if self.widgets.is_none() && (action == "widgetConfigure" || r["value"]["page"] == "widgets") {
                    return json!({"success":false,"message":"小组件系统已关闭"});
                }
                let page=match action{
                    "todoEdit" if id.is_empty()||self.todos.items.iter().any(|t|t.id==id)=>"todos",
                    "widgetConfigure" if self.widgets.as_ref().is_some_and(|widgets| widgets.desktop.items.iter().any(|p|p.id==id))=>"widgets",
                    ""=>r["value"]["page"].as_str().unwrap_or(""),
                    _=>return json!({"success":false,"message":"目标已移除或请求无效"}),
                };
                self.show_settings_page(page);
                if !action.is_empty(){self.pending_center_action=json!({"action":action,"id":id});}
                json!({"success":true})
            }
            "exit" => {
                let _ = PostMessageW(Some(self.hwnd), WM_CLOSE, WPARAM(0), LPARAM(0));
                json!({"success":true})
            }
            "synchronize" => {
                if let Some(n) = r["value"]
                    .as_f64()
                    .filter(|n| n.is_finite() && (0.0..=86400.).contains(n))
                {
                    self.command("synchronize", n);
                    json!({"success":true})
                } else {
                    json!({"success":false,"message":"请输入有效的播放秒数"})
                }
            }
            "previewAppearance" => {
                let key = r["value"]["key"].as_str().unwrap_or("");
                if !config::is_acrylic_value(key) {
                    return json!({"success":false,"message":"只支持亚克力外观预览"});
                }
                match config::validate_setting(
                    json!({"key":key,"value":r["value"]["value"],"settings":self.settings}),
                ) {
                    Ok(next) => {
                        self.acrylic_preview[key] = next[key].clone();
                        self.dirty = true;
                        json!({"success":true})
                    }
                    Err(e) => json!({"success":false,"message":e}),
                }
            }
            "wechatWarningOpen" => {
                let Some(id) = r["value"].as_str().filter(|id| !id.is_empty() && id.len() <= 64) else {
                    return json!({"success":false,"message":"警告确认标识无效"});
                };
                self.wechat_warning = Some((id.to_owned(), Instant::now()));
                json!({"success":true})
            }
            "wechatWarningCancel" => {
                if self.wechat_warning.as_ref().is_some_and(|(id, _)| r["value"].as_str() == Some(id.as_str())) {
                    self.wechat_warning = None;
                }
                json!({"success":true})
            }
            "update"
            | "wechatWarningConfirm"
            | "resetAppearance"
            | "resetMotion"
            | "resetSettingsColors"
            | "soundSelect"
            | "resetBuiltinSounds" => {
                let previous_geometry = self.music_geometry();
                let old = self.settings.clone();
                let next = if command == "wechatWarningConfirm" {
                    let eligible = self.wechat_warning.as_ref().is_some_and(|(id, opened)| {
                        r["value"].as_str() == Some(id.as_str())
                            && (Duration::from_secs(10)..=Duration::from_secs(600)).contains(&opened.elapsed())
                    });
                    if !eligible {
                        return json!({"success":false,"message":"请重新打开警告，等待至少 10 秒并点击确认"});
                    }
                    self.wechat_warning = None;
                    let mut s = old.clone();
                    s["WeChatTaskbarWarningAccepted"] = json!(true);
                    s["WeChatMessageHintsEnabled"] = json!(true);
                    Ok(s)
                } else if command == "update" && r["value"]["key"] == "WeChatMessageHintsEnabled" && r["value"]["value"] == true {
                    Err("请在控制中心阅读警告并确认后再开启微信提醒".into())
                } else if command == "soundSelect" {
                    sound::select(
                        &old,
                        r["value"]["category"].as_str().unwrap_or(""),
                        r["value"]["source"].as_str().unwrap_or("Builtin"),
                        r["value"]["kind"].as_str().unwrap_or(""),
                    )
                } else if command == "resetBuiltinSounds" {
                    Ok(sound::reset_builtin(&old))
                } else if command == "resetMotion" {
                    let mut s = old.clone();
                    s["Motion"] = serde_json::to_value(motion::Options::default()).unwrap();
                    s["Animation"] = json!(true);
                    Ok(s)
                } else if command == "resetSettingsColors" {
                    let mut s = old.clone();
                    s["SettingsLightAccentColor"] = json!("#2563EB");
                    s["SettingsDarkAccentColor"] = json!("#6EA8FF");
                    Ok(s)
                } else if command == "resetAppearance" {
                    let mut s = old.clone();
                    s["CompactWidth"] = json!(260.);
                    s["FontSize"] = json!(14.);
                    s["Floating"] = json!(false);
                    Ok(s)
                } else {
                    config::validate_setting(
                        json!({"key":r["value"]["key"],"value":r["value"]["value"],"settings":old}),
                    )
                };
                let mut next = match next {
                    Ok(v) => v,
                    Err(e) => return json!({"success":false,"message":e}),
                };
                let key = r["value"]["key"].as_str().unwrap_or("");
                if key == "TaskbarPosition" {
                    next["TaskbarDockAlign"] = json!("Free");
                }
                if key == "IslandSizeMode" && next[key] == old[key] {
                    return json!({"success":true,"message":"已保存"});
                }
                let size_mode_origin = if key == "IslandSizeMode"
                    && !self.taskbar_mode()
                    && !self.user_hidden
                    && self.opacity > 0.01
                {
                    let now = self.start.elapsed().as_secs_f64();
                    let (rect, rad, sm, mm, _cm) = self.live_morph_origin(now);
                    Some((now, rect, rad, sm, mm))
                } else {
                    None
                };
                self.settings = next;
                config::resolve_render_font(&mut self.settings, &self.data.join("settings.json"));
                let saved = if !self.demo && r["value"]["key"] == "AutoStart" {
                    self.apply_startup()
                } else {
                    self.save()
                };
                if let Err(e) = saved {
                    self.settings = old;
                    return json!({"success":false,"message":e});
                }
                if key == "MailExtensionEnabled" {
                    if !self.flag("MailExtensionEnabled", true) {
                        self.cancel_extension_alerts("otp:imap:");
                    }
                    return json!({"success":true});
                }
                if key == "WidgetSystemEnabled" {
                    self.sync_widget_runtime();
                    return json!({"success":true});
                }
                if r["value"]["key"] == "MusicCustomLayout"
                    || r["value"]["key"] == "MusicExpandedLayout"
                {
                    self.music_custom = lyric_core::custom_layout::Layout::from_value(
                        &self.settings["MusicCustomLayout"],
                    )
                    .unwrap_or_default();
                    self.custom_from = None;
                    let final_height = self.card_height();
                    // Preset cards retain their own complete geometry and use a short entrance transform.
                    if r["value"]["key"] == "MusicCustomLayout"
                        && self.flag("Animation", true)
                        && self.expanded
                    {
                        self.custom_from = Some(previous_geometry);
                        self.custom_start = Instant::now();
                    }
                    self.layout.host.h = self.layout.host.h.max(final_height + 72.);
                    self.dirty = true;
                }
                if matches!(
                    key,
                    "Display"
                        | "Floating"
                        | "CenterX"
                        | "TopFraction"
                        | "TaskbarModeEnabled"
                        | "TaskbarAlwaysShow"
                        | "TaskbarStyle"
                        | "TaskbarDockAlign"
                        | "TaskbarPosition"
                        | "TaskbarWidth"
                ) {
                    if matches!(key, "TaskbarModeEnabled" | "TaskbarAlwaysShow") {
                        if self.taskbar_mode() {
                            self.island_morph.cancel();
                            self.user_hidden = false;
                            self.hidden_mini = false;
                            self.edge_revealed = false;
                            self.restore_hidden = false;
                            if self.taskbar_always_show() {
                                self.hide_at = None;
                                self.missing_since = None;
                                self.display_wanted = true;
                            }
                            self.fade(1.);
                            if key == "TaskbarModeEnabled" {
                                let (r, rad) = self.shape();
                                let now = self.start.elapsed().as_secs_f64();
                                self.banner.dismiss(r, rad, now, false, self.base_needed());
                                self.osd_banner.dismiss(r, rad, now, false, self.base_needed());
                            }
                        } else if key == "TaskbarModeEnabled" {
                            unsafe { self.top_popup.clear(); }
                        }
                    }
                    let _ = unsafe { self.position() };
                    self.refresh_components();
                    self.poll();
                    self.dirty = true;
                }
                if key == "IslandModuleOrder" { self.refresh_components(); self.dirty = true; }
                if matches!(key, "HideIslandWhenFullscreen" | "Display" | "TaskbarModeEnabled") {
                    if let Err(error) = unsafe { self.poll_island_visibility(true) } {
                        self.error = Some(error.to_string());
                    }
                }
                if key == "EdgeHoverRevealEnabled" && !self.flag("EdgeHoverRevealEnabled", false) {
                    self.edge_hover_since = None;
                    if self.edge_revealed {
                        self.edge_revealed = false;
                        if self.user_hidden && !self.banner.visible() {
                            self.fade(0.);
                        }
                    }
                }
                if key == "AppUsageRemindersEnabled" { self.last_awake = awake_ms(); }
                if config::is_paint_setting(key) {
                    if let Some(values) = self.acrylic_preview.as_object_mut() {
                        values.remove(key);
                    }
                    self.dirty = true;
                    self.sync_bottom_material();
                    return json!({"success":true,"message":"已保存"});
                }
                if r["value"]["key"] == "NotificationHistoryDays" {
                    self.history.prune(
                        self.settings["NotificationHistoryDays"]
                            .as_u64()
                            .unwrap_or(7)
                            .clamp(1, 30) as u32,
                        std::time::SystemTime::now()
                            .duration_since(std::time::UNIX_EPOCH)
                            .unwrap_or_default()
                            .as_secs() as i64,
                    );
                }
                if let Some(listener) = &self.notification_listener {
                    listener.configure(notifications::Policy::from_settings(&self.settings));
                }
                if r["value"]["key"] == "QuickReminderHotkey" && !self.demo {
                    if let Err(e) = unsafe { self.register_hotkey() } {
                        self.settings = old.clone();
                        let _ = self.save();
                        let _ = unsafe { self.register_hotkey() };
                        return json!({"success":false,"message":e});
                    }
                }
                if r["value"]["key"] == "FocusPauseOnLock" && !self.flag("FocusPauseOnLock", false)
                {
                    self.focus_resume = None;
                    if let Err(e) = self.timers.clear_lock_pauses() {
                        self.error = Some(e);
                    }
                }
                if !self.notification_preview
                    && self.banner.visible()
                    && (self.flag("PauseNotifications", false)
                        || (self.banner_todo.is_none()
                            && (!self.flag("NotificationsEnabled", true)
                                || self.banner.notice.as_ref().is_some_and(|n| {
                                    !notifications::Policy::from_settings(&self.settings)
                                        .permits(&n.app_id, &n.app_name)
                                }))))
                {
                    let (r, rad) = self.shape();
                    self.banner.dismiss(
                        r,
                        rad,
                        self.start.elapsed().as_secs_f64(),
                        self.flag("Animation", true),
                        self.base_needed(),
                    );
                }
                if let Some(b) = &self.backend {
                    b.apply(self.settings.clone());
                }
                if let Err(e) = self.position() {
                    self.error = Some(e.to_string());
                    return json!({"success":false,"message":e.to_string()});
                }
                if let Some((now, from_rect, from_rad, from_strip, from_mini)) = size_mode_origin {
                    self.poll();
                    let default_h = compact::collapsed_height(self.mini());
                    let (tw, th) = unsafe { self.measure_compact_layout() }
                        .unwrap_or((self.compact_base(), default_h));
                    self.compact_size = compact::Resize::new(tw, th);
                    self.layout.set_compact(tw, th);
                    let to_mode = if self.mini() {
                        morph_transition::IslandMode::Mini
                    } else {
                        morph_transition::IslandMode::Normal
                    };
                    let target_rect = self.layout.capsule;
                    let target_rad = self.capsule_corner_radius(th);
                    let duration_ms = if to_mode == morph_transition::IslandMode::Mini {
                        self.options().collapse_duration
                    } else {
                        self.options().duration
                    };
                    self.island_morph.transition(
                        from_rect,
                        from_rad,
                        from_strip,
                        from_mini,
                        to_mode,
                        target_rect,
                        target_rad,
                        now,
                        self.flag("Animation", true),
                        duration_ms,
                    );
                }
                if r["value"]["key"] == "SystemStateHintPlacement" {
                    unsafe {
                        self.bottom_osd.clear();
            self.top_popup.clear();
                    }
                    let now = self.start.elapsed().as_secs_f64();
                    let (r, rad) = self.shape();
                    self.osd_banner
                        .dismiss(r, rad, now, false, self.base_needed());
                }
                if r["value"]["key"] == "MusicExpandedLayout" {
                    self.music_console_lyrics = false;
                    self.start_music_shift();
                }
                if matches!(
                    key,
                    "ProgressBarStyle"
                        | "ProgressBarThumb"
                        | "ProgressBarThumbEnabled"
                        | "ProgressBarThumbSpin"
                        | "TransportTheme"
                ) {
                    self.dirty = true;
                }
                if r["value"]["key"] == "IslandSizeMode" {
                    self.swipe = None;
                    self.press_origin = None;
                    self.dragging = None;
                    self.seeking = false;
                    self.hover = 0;
                    self.pressed = 0;
                    self.refresh_lyric_translation();
                    self.input_region = None;
                }
                if [
                    "SystemStateHintsEnabled",
                    "CapsLockHintEnabled",
                    "NumLockHintEnabled",
                    "MicrophoneMuteHintEnabled",
                    "TouchpadHintEnabled",
                ]
                .contains(&r["value"]["key"].as_str().unwrap_or(""))
                {
                    self.apply_osd();
                }
                if key == "IslandKeepVisibleEnabled" {
                    if self.flag("IslandKeepVisibleEnabled", false) {
                        self.hide_at = None;
                        self.missing_since = None;
                        self.display_wanted = true;
                        if !self.user_hidden { self.fade(1.); }
                    }
                    self.poll();
                    self.dirty = true;
                }
                if [resident::TIME, resident::SYSTEM, resident::DEVICES].contains(&key) {
                    self.refresh_components();
                }
                self.sync_bottom_material();
                self.transition = None;
                self.frame = if self.expanded {
                    Frame::expanded()
                } else {
                    Frame::hidden(self.options())
                };
                json!({"success":true,"message":"已保存"})
            }
            _ => json!({"success":false,"message":"不支持的操作"}),
        }
    }
}
/// True when `pid` owns a visible, on-screen top-level window. The Go center
/// parks a hidden window at -21333,-21333, which must not count as success.
fn center_window_visible(pid: u32) -> bool {
    struct Probe {
        pid: u32,
        found: bool,
    }
    unsafe extern "system" fn visit(hwnd: HWND, lparam: LPARAM) -> windows::core::BOOL {
        unsafe {
            let probe = &mut *(lparam.0 as *mut Probe);
            let mut owner = 0u32;
            GetWindowThreadProcessId(hwnd, Some(&mut owner));
            if owner == probe.pid && IsWindowVisible(hwnd).as_bool() {
                let mut rect = RECT::default();
                if GetWindowRect(hwnd, &mut rect).is_ok()
                    && rect.right - rect.left >= 200
                    && rect.bottom - rect.top >= 200
                    && rect.left > -10000
                    && rect.top > -10000
                {
                    probe.found = true;
                }
            }
            true.into()
        }
    }
    let mut probe = Probe { pid, found: false };
    unsafe {
        let _ = EnumWindows(Some(visit), LPARAM(&mut probe as *mut _ as isize));
    }
    probe.found
}
/// A center belongs to the native instance that spawned it. At startup this
/// process is the only live island for its data path, so every center whose
/// parent is dead (or is this just-started pid) is a leftover from an earlier
/// run: it holds the single-instance mutex and the wake event, which is why
/// clicking settings used to do nothing. Centers owned by another live native
/// instance (multi-instance test pipes) are left alone.
fn reap_foreign_centers() {
    unsafe {
        let Ok(snapshot) = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0) else {
            return;
        };
        let mut natives = std::collections::HashSet::new();
        let mut centers = Vec::new();
        let mut entry = PROCESSENTRY32W {
            dwSize: std::mem::size_of::<PROCESSENTRY32W>() as u32,
            ..Default::default()
        };
        if Process32FirstW(snapshot, &mut entry).is_ok() {
            loop {
                let end = entry
                    .szExeFile
                    .iter()
                    .position(|c| *c == 0)
                    .unwrap_or(entry.szExeFile.len());
                let name = String::from_utf16_lossy(&entry.szExeFile[..end]);
                if name.eq_ignore_ascii_case("LyricIsland.exe") {
                    natives.insert(entry.th32ProcessID);
                } else if name.eq_ignore_ascii_case("LyricIsland.Center.exe") {
                    centers.push((entry.th32ProcessID, entry.th32ParentProcessID));
                }
                if Process32NextW(snapshot, &mut entry).is_err() {
                    break;
                }
            }
        }
        let _ = CloseHandle(snapshot);
        let own = std::process::id();
        for (pid, parent) in centers {
            if parent != own && parent != 0 && natives.contains(&parent) {
                continue;
            }
            if let Ok(handle) = OpenProcess(PROCESS_TERMINATE, false, pid) {
                let _ = TerminateProcess(handle, 0);
                let _ = CloseHandle(handle);
            }
        }
    }
}
unsafe extern "system" fn visual_wndproc(
    hwnd: HWND,
    msg: u32,
    wparam: WPARAM,
    lparam: LPARAM,
) -> LRESULT {
    match msg {
        WM_ERASEBKGND => LRESULT(1),
        WM_NCHITTEST => LRESULT(HTTRANSPARENT as isize),
        WM_MOUSEACTIVATE => LRESULT(MA_NOACTIVATE as isize),
        WM_PAINT => {
            let mut paint = PAINTSTRUCT::default();
            let _ = BeginPaint(hwnd, &mut paint);
            let _ = EndPaint(hwnd, &paint);
            LRESULT(0)
        }
        _ => DefWindowProcW(hwnd, msg, wparam, lparam),
    }
}
fn within_click_slop(origin: Option<(f64, f64)>, x: f64, y: f64) -> bool {
    origin.is_some_and(|(down_x, down_y)| (x - down_x).hypot(y - down_y) <= 8.)
}

unsafe extern "system" fn wndproc(hwnd: HWND, msg: u32, wparam: WPARAM, lparam: LPARAM) -> LRESULT {
    if msg == WM_NCCREATE {
        let create = &*(lparam.0 as *const CREATESTRUCTW);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, create.lpCreateParams as isize);
        return LRESULT(1);
    }
    if msg == WM_DESTROY {
        let mut icon = NOTIFYICONDATAW {
            cbSize: std::mem::size_of::<NOTIFYICONDATAW>() as u32,
            hWnd: hwnd,
            uID: 1,
            ..Default::default()
        };
        let _ = Shell_NotifyIconW(NIM_DELETE, &mut icon);
        PostQuitMessage(0);
        return LRESULT(0);
    }
    if msg == WM_NCDESTROY {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    if msg == WM_DPICHANGED || msg == WM_DISPLAYCHANGE || (msg == WM_SETTINGCHANGE && wparam.0 == SPI_SETWORKAREA.0 as usize) {
        // SetWindowPos can deliver WM_DPICHANGED synchronously. Reflow after
        // the original App borrow is released and both HWNDs have moved.
        lyric_backend::displays::invalidate();
        let _ = PostMessageW(Some(hwnd), WM_REPOSITION_DISPLAY, WPARAM(0), LPARAM(0));
        return LRESULT(0);
    }
    if msg == taskbar_created_msg() {
        let ptr = GetWindowLongPtrW(hwnd, GWLP_USERDATA) as *const RefCell<App>;
        if !ptr.is_null() {
            if let Ok(mut app) = (*ptr).try_borrow_mut() {
                if app.taskbar_mode() {
                    app.last_taskbar_probe = None;
                    let _ = app.position();
                    let _ = window_level::apply(app.visual_hwnd, app.hwnd, true, !app.island_suppressed() && app.opacity > 0.001);
                    app.dirty = true;
                }
            }
        }
        return LRESULT(0);
    }
    let ptr = GetWindowLongPtrW(hwnd, GWLP_USERDATA) as *const RefCell<App>;
    if !ptr.is_null() {
        if let Ok(mut app) = (*ptr).try_borrow_mut() {
            let a = &mut *app;
            match msg {
                WM_NCHITTEST => {
                    let mut pt = POINT {
                        x: (lparam.0 as u16 as i16) as i32,
                        y: ((lparam.0 >> 16) as u16 as i16) as i32,
                    };
                    let _ = ScreenToClient(hwnd, &mut pt);
                    let s = GetDpiForWindow(hwnd).max(96) as f64 / 96.;
                    let (px, py) = (pt.x as f64 / s, pt.y as f64 / s);
                    if a.island_morph.active() && !a.alerts.visible() && !a.banner.visible() {
                        let p = a.island_morph.presentation(a.start.elapsed().as_secs_f64(), a.layout.host);
                        return LRESULT(if inside_round_rect(p.rect, p.radius, px, py) {
                            HTCLIENT as isize
                        } else {
                            HTTRANSPARENT as isize
                        });
                    }
                    if a.hidden_edge() {
                        return LRESULT(if a.hidden_edge_hit_rect().contains(px, py) {
                            HTCLIENT as isize
                        } else {
                            HTTRANSPARENT as isize
                        });
                    }
                    return LRESULT(if a.hit(px, py) < 0 {
                        HTTRANSPARENT as isize
                    } else {
                        HTCLIENT as isize
                    });
                }
                WM_DEVICECHANGE => {
                    if a.flag("DeviceRemindersEnabled", true) {
                        a.devices.message(wparam.0, lparam.0);
                    }
                    return LRESULT(0);
                }
                WM_INPUT_DEVICE_CHANGE => {
                    if a.flag("DeviceRemindersEnabled", true) {
                        a.devices.input_change(wparam.0 as u32, lparam.0);
                    }
                    return LRESULT(0);
                }
                osd::WM_OSD => {
                    a.pending_osd |= wparam.0 as u32;
                    let _ = SetTimer(Some(hwnd), osd::OSD_TIMER, 45, None);
                    return LRESULT(0);
                }
                WM_TIMER => {
                    if wparam.0 == osd::OSD_TIMER {
                        let _ = KillTimer(Some(hwnd), osd::OSD_TIMER);
                        a.flush_osd();
                        return LRESULT(0);
                    }
                }
                WM_KILLFOCUS if a.agent_view().editing => { a.end_agent_edit(false,false); }
                WM_CHAR if a.agent_view().editing => {
                    match wparam.0 as u16 {
                        8 => {
                            if a.agent_view_mut().draft.pop().is_some_and(|c|(0xdc00..=0xdfff).contains(&c)) && a.agent_view().draft.last().is_some_and(|c|(0xd800..=0xdbff).contains(c)) {a.agent_view_mut().draft.pop();}
                        }
                        13 => a.end_agent_edit(true,true),
                        27 => a.end_agent_edit(false,true),
                        c if c >= 32 && c != 127 && a.agent_view().draft.len() < 240 => a.agent_view_mut().draft.push(c),
                        _ => {}
                    }
                    a.dirty=true;
                    return LRESULT(0);
                }
                WM_MOUSEACTIVATE => return LRESULT(MA_NOACTIVATE as isize),
                WM_ERASEBKGND => return LRESULT(1),
                WM_PAINT => {
                    let mut p = PAINTSTRUCT::default();
                    let _ = BeginPaint(hwnd, &mut p);
                    let _ = EndPaint(hwnd, &p);
                    a.dirty = true;
                    return LRESULT(0);
                }
                WM_MOUSEWHEEL => {
                    let mut point=POINT{x:lparam.0 as u16 as i16 as i32,y:(lparam.0>>16) as u16 as i16 as i32};
                    let _=ScreenToClient(hwnd,&mut point);
                    let scale=GetDpiForWindow(hwnd).max(96) as f64/96.;
                    let (px, py) = (point.x as f64 / scale, point.y as f64 / scale);
                    if a.expanded && a.music_queue.is_some() {
                        // Only a real list scrolls; the empty state has nothing to move.
                        if let Some(queue) = a.music_queue.as_mut() {
                            let max = island_work::music_queue_max_scroll(queue.items.len());
                            if max > 0. {
                                let delta = ((wparam.0 >> 16) as u16 as i16) as f64;
                                queue.scroll_target = (queue.scroll_target - (delta / 120.) * island_work::QUEUE_ROW_STEP).clamp(0., max);
                                a.dirty = true;
                                return LRESULT(0);
                            }
                        }
                    }
                    if a.expanded && a.selected == "todos" {
                        let count = a.panel.as_ref().map(|p| p.tasks.len()).unwrap_or(0);
                        let a1 = a.a1_panel_shell();
                        let max = if a1 { layout::a1_todo_max_scroll(a.layout.card.h, count) } else { layout::todo_max_scroll(a.layout.card.h, count) };
                        if max > 0. {
                            let delta = ((wparam.0 >> 16) as u16 as i16) as f64;
                            let step = if a1 { layout::A1_TODO_ROW_STEP } else { 46. };
                            a.todo_scroll_target = (a.todo_scroll_target - (delta / 120.) * step).clamp(0., max);
                            a.dirty = true;
                            return LRESULT(0);
                        }
                    }
                    let hit = a.hit(px, py);
                    if matches!(hit, volume::BUTTON | volume::RAIL) {
                        let demo = a.demo;
                        a.volume.wheel((wparam.0>>16) as u16 as i16, demo);
                        a.hover = hit;
                        a.dirty = true;
                        return LRESULT(0);
                    }
                }
                WM_RBUTTONDOWN => {
                    if a.user_hidden {
                        a.reveal_hidden_edge();
                        a.pressed = -1;
                    } else if (a.practice.is_none() || a.practice_step() == Some(PracticeStep::Hide))
                        && !a.taskbar_mode()
                        && !a.banner.visible()
                        && !a.alerts.visible()
                    {
                        a.hide_by_gesture();
                    }
                    return LRESULT(0);
                }
                WM_LBUTTONDOWN => {
                    a.press_origin = None;
                    if a.user_hidden {
                        if a.hidden_edge() {
                            a.reveal_hidden_edge_to_card();
                        } else {
                            a.reveal_hidden_edge();
                        }
                        a.pressed = -1;
                        return LRESULT(0);
                    }
                    let s = GetDpiForWindow(hwnd).max(96) as f64 / 96.;
                    let x = (lparam.0 as u16 as i16) as f64 / s;
                    let y = ((lparam.0 >> 16) as u16 as i16) as f64 / s;
                    a.pressed = a.hit(x, y);
                    a.diag(&format!("lbutton-down-{x:.1}-{y:.1}-{}", a.pressed));
                    a.press_origin = (a.pressed >= 0).then_some((x, y));
                    a.press_module = a.selected.clone();
                    a.press_binding = Default::default();
                    if a.selected == "todos" && a.pressed >= 0 {
                        let surface = if a.a1_panel_shell() { a.todo_work.surface.clone() } else { island_work::TodoSurface::List };
                        let task_id = if (1000..1200).contains(&a.pressed) {
                            let index = (a.pressed % 100) as usize;
                            a.panel.as_ref().and_then(|p| p.tasks.get(index)).map(|task| task.id.clone())
                        } else { None };
                        a.press_binding.todo(surface, a.pressed, task_id, 0.);
                    }
                    a.agent_pressed_token=a.agent_view().prompt.as_ref().map(|p|p.token);
                    // 用户主动交互时若正处于边缘临时浮现状态，转为常态显示
                    if a.edge_revealed && a.pressed >= 0 {
                        a.user_hidden = false;
                        a.hidden_mini = false;
                        a.edge_revealed = false;
                        a.edge_leave_since = None;
                        a.manual_until = Some(Instant::now() + Duration::from_secs(6));
                    }
                    a.float_drag_arm = None;
                    a.liquid_dragging = false;
                    // 自由悬浮开关只影响摆放位置，不再决定拖拽能力：岛的非控件区域
                    // 一律可开始原地液体拖拽。Mini/展开卡都适用，任务栏模式除外。
                    if !a.taskbar_mode()
                        && !a.banner.visible()
                        && !a.alerts.visible()
                        && matches!(a.pressed, 0 | 1 | 13)
                    {
                        let mut cursor = POINT::default();
                        let mut bounds = RECT::default();
                        let _ = GetCursorPos(&mut cursor);
                        let _ = GetWindowRect(hwnd, &mut bounds);
                        a.float_drag_arm = Some((
                            POINT {
                                x: (lparam.0 as u16 as i16) as i32,
                                y: ((lparam.0 >> 16) as u16 as i16) as i32,
                            },
                            cursor,
                            bounds,
                        ));
                        a.begin_float_drag();
                    }
                    if a.can_swipe(a.pressed) {
                        a.swipe = Some(activities::Swipe::new(x, y));
                    }
                    a.dirty = true;
                    if a.pressed == 2 {
                        a.activate(2);
                        a.pressed = 0;
                    } else {
                        SetCapture(hwnd);
                        if a.pressed == 10 && a.snapshot["canSeek"] == true {
                            a.seeking = true;
                            a.seek_track =
                                a.snapshot["track"]["id"].as_str().unwrap_or("").to_string();
                            a.update_seek(x);
                        } else if a.pressed == volume::RAIL {
                            a.begin_volume_drag(x);
                        }
                    }
                    return LRESULT(0);
                }
                WM_MOUSEMOVE => {

                    let scale = GetDpiForWindow(hwnd).max(96) as f64 / 96.;
                    if let Some((down_pt, start_cursor, _)) = a.float_drag_arm {
                        if !a.liquid_dragging {
                            let cx = (lparam.0 as u16 as i16) as i32;
                            let cy = ((lparam.0 >> 16) as u16 as i16) as i32;
                            let dx = cx - down_pt.x;
                            let dy = cy - down_pt.y;
                            let dist_sq = dx * dx + dy * dy;
                            if dist_sq >= (6. * scale).round().powi(2) as i32 {
                                // 原版多卡切换：横向滑动优先于原地液体拖拽。滑动一旦
                                // 成立就放弃按压形变，把这次手势交回 Swipe/cycle 路径；
                                // 纵向或斜向拖拽仍走液体形变。
                                if a.swipe.is_some() && dx.abs() > dy.abs() {
                                    a.float_drag_arm = None;
                                    a.finish_float_drag();
                                } else {
                                    a.liquid_dragging = true;
                                    a.swipe = None;
                                    a.pressed = -1;
                                    SetCapture(hwnd);
                                }
                            }
                        }
                        if a.liquid_dragging {
                            // 窗口原点/矩形完全不动：弹性位移与缩放只作用于画面。
                            let mut cur = POINT::default();
                            let _ = GetCursorPos(&mut cur);
                            let dx = (cur.x - start_cursor.x) as f64 / scale;
                            let dy = (cur.y - start_cursor.y) as f64 / scale;
                            a.update_float_drag(dx, dy);
                            return LRESULT(0);
                        }
                    }
                    let x = (lparam.0 as u16 as i16) as f64 / scale;
                    let y = ((lparam.0 >> 16) as u16 as i16) as f64 / scale;
                    if !within_click_slop(a.press_origin, x, y) {
                        a.press_origin = None;
                    }
                    if let Some(swipe) = &mut a.swipe {
                        swipe.update(x, y);
                        if swipe.active {
                            a.pressed = -1;
                            a.dirty = true;
                        }
                    }
                    // 原版多卡切换：展开与收起态都可用横向滑动预览/切换到相邻模块。
                    if let Some(swipe) = a.swipe.filter(|s| s.active) {
                        let direction = if swipe.dx < 0. { 1 } else { -1 };
                        let n = a.components.len();
                        if n > 1 {
                            let i = a
                                .components
                                .iter()
                                .position(|c| c == &a.selected)
                                .unwrap_or(0);
                            let target = a.components
                                [(i as i32 + direction).rem_euclid(n as i32) as usize]
                                .clone();
                            if target != a.drag_target {
                                a.drag_panel = a.component_panel(&target);
                                a.drag_target = target;
                            }
                        }
                    }
                    if a.seeking {
                        let s = GetDpiForWindow(hwnd).max(96) as f64 / 96.;
                        a.update_seek((lparam.0 as u16 as i16) as f64 / s);
                    }
                    if a.volume_dragging {
                        a.update_volume_drag(x);
                    }
                    return LRESULT(0);
                }
                WM_LBUTTONUP => {
                    let float_press = a.float_drag_arm.is_some();
                    let liquid = std::mem::replace(&mut a.liquid_dragging, false);
                    a.float_drag_arm = None;
                    a.dragging = None;
                    let press_origin = a.press_origin.take();
                    let press_module = std::mem::take(&mut a.press_module);
                    let swipe = a.swipe.take();
                    let seeking = std::mem::take(&mut a.seeking);
                    let volume_dragging = a.finish_volume_drag();
                    let pressed = std::mem::replace(&mut a.pressed, 0);
                    let same_agent_prompt=a.agent_pressed_token.take()==a.agent_view().prompt.as_ref().map(|p|p.token);
                    let seek_track = std::mem::take(&mut a.seek_track);
                    let _ = ReleaseCapture();
                    if liquid || float_press {
                        a.finish_float_drag();
                    }
                    if liquid {
                        // 液体拖拽结束：画面弹回原位，窗口从未移动，也不写位置记忆。
                        if a.practice.is_some() {
                            a.practice_event(PracticeStep::Move);
                        }
                        a.dirty = true;
                        return LRESULT(0);
                    }
                    let s = GetDpiForWindow(hwnd).max(96) as f64 / 96.;
                    let x = (lparam.0 as u16 as i16) as f64 / s;
                    let y = ((lparam.0 >> 16) as u16 as i16) as f64 / s;
                    let hit = a.hit(x, y);
                    if let Some(swipe) = swipe {
                        if a.finish_swipe(swipe) {
                            return LRESULT(0);
                        }
                    }
                    if seeking {
                        if !seek_track.is_empty()
                            && a.snapshot["track"]["id"].as_str() == Some(seek_track.as_str())
                        {
                            a.command(
                                "seek",
                                a.seek_fraction
                                    * a.snapshot["track"]["durationSeconds"]
                                        .as_f64()
                                        .unwrap_or(0.),
                            );
                        }
                    } else if !volume_dragging
                        && hit == pressed
                        && hit >= 0
                        && press_module == a.selected
                        && within_click_slop(press_origin, x, y)
                        && (hit < agent_island::COLLAPSE || same_agent_prompt)
                    {
                        a.activate(hit)
                    }
                    a.pressed = 0;
                    a.dirty = true;
                    return LRESULT(0);
                }
                WM_CAPTURECHANGED | WM_CANCELMODE => {
                    let float_active = a.float_drag_arm.is_some() || a.liquid_dragging;
                    a.float_drag_arm = None;
                    a.liquid_dragging = false;
                    a.dragging = None;
                    a.press_origin = None;
                    if let Some(swipe) = a.swipe.take() {
                        if swipe.active {
                            a.slide.set(swipe.dx);
                            a.slide_outgoing = false;
                            a.switching = a.flag("Animation", true);
                        }
                    }
                    a.drag_target.clear();
                    a.drag_panel = None;
                    a.seeking = false;
                    a.volume_dragging = false;
                    if float_active {
                        // 捕获丢失同样只是画面弹回，窗口保持原矩形、不写位置记忆。
                        a.finish_float_drag();
                    }
                    a.pressed = 0;
                    a.dirty = true;
                    return LRESULT(0);
                }
                WM_APPLY_WINDOW_LEVEL => {
                    if let Err(e) = window_level::apply(
                        a.visual_hwnd,
                        a.hwnd,
                        a.effective_topmost(),
                        false,
                    ) {
                        a.error = Some(e.to_string());
                    }
                    return LRESULT(0);
                }
                WM_REPOSITION_DISPLAY => {
                    if a.dragging.is_some() {
                        return LRESULT(0);
                    }
                    if let Err(e) = a.position().and_then(|()| a.poll_island_visibility(true)) {
                        a.error = Some(e.to_string());
                    }
                    return LRESULT(0);
                }
                WM_WTSSESSION_CHANGE => {
                    let mut session = 0u32;
                    let _ = ProcessIdToSessionId(GetCurrentProcessId(), &mut session);
                    if lparam.0 as u32 == session {
                        if wparam.0 as u32 == WTS_SESSION_LOCK {
                            a.pending_osd = 0;
                            if a.osd_banner.visible() {
                                let now = a.start.elapsed().as_secs_f64();
                                let (r, rad) = a.shape();
                                a.osd_banner.dismiss(r, rad, now, false, a.base_needed());
                            }
                            a.on_lock();
                        } else if wparam.0 as u32 == WTS_SESSION_UNLOCK {
                            a.osd.resync();
                            a.on_unlock();
                        }
                    }
                    return LRESULT(0);
                }
                WM_HOTKEY => {
                    if wparam.0 == 1 {
                        a.pending_action = Some("quickReminder".into());
                        a.show_settings_page("overview");
                    }
                    return LRESULT(0);
                }
                WM_SETTINGS => {
                    let requests = REQUESTS
                        .get_or_init(Default::default)
                        .lock()
                        .map(|mut q| std::mem::take(&mut *q))
                        .unwrap_or_default();
                    for (r, tx) in requests {
                        let response = a.request(r);
                        let _ = tx.send(response);
                    }
                    return LRESULT(0);
                }
                WM_TRAY => {
                    if lparam.0 as u32 == WM_RBUTTONUP {
                        let mut p = POINT::default();
                        let _ = GetCursorPos(&mut p);
                        let menu = CreatePopupMenu();
                        if let Ok(menu) = menu {
                            for (id, text) in [
                                (1, w!("展开灵动岛")),
                                (2, w!("显示 / 隐藏灵动岛")),
                                (3, w!("设置")),
                                (5, w!("重启点屿")),
                                (4, w!("退出")),
                            ] {
                                let _ = AppendMenuW(menu, MF_STRING, id, text);
                            }
                            let active = a.flag("NotificationsEnabled", true)
                                && !a.flag("PauseNotifications", false);
                            let label = if !a.flag("NotificationsEnabled", true) {
                                w!("开启通知")
                            } else if a.flag("PauseNotifications", false) {
                                w!("恢复通知（已暂停）")
                            } else {
                                w!("暂停通知（已开启）")
                            };
                            let flags = if active {
                                MF_STRING | MF_CHECKED
                            } else {
                                MF_STRING | MF_UNCHECKED
                            };
                            let _ = InsertMenuW(menu, 3, flags | MF_BYPOSITION, 6, label);
                            let startup_flags = MF_STRING
                                | MF_BYPOSITION
                                | if a.flag("AutoStart", true) {
                                    MF_CHECKED
                                } else {
                                    MF_UNCHECKED
                                };
                            let _ = InsertMenuW(menu, 3, startup_flags, 7, w!("开机启动"));
                            let _ = SetForegroundWindow(hwnd);
                            let selected = TrackPopupMenuEx(
                                menu,
                                (TPM_RETURNCMD | TPM_RIGHTBUTTON).0,
                                p.x,
                                p.y,
                                hwnd,
                                None,
                            )
                            .0;
                            let _ = DestroyMenu(menu);
                            let command = match selected {
                                1 => "expand",
                                2 => "",
                                3 => "settings",
                                5 => "restart",
                                6 => "toggleNotifications",
                                4 => "exit",
                                _ => "",
                            };
                            if selected == 7 {
                                let enabled = !a.flag("AutoStart", true);
                                let result=a.request(json!({"version":1,"command":"update","value":{"key":"AutoStart","value":enabled}}));
                                if result["success"] != true {
                                    a.error = Some(
                                        result["message"]
                                            .as_str()
                                            .unwrap_or("开机启动设置未保存")
                                            .to_owned(),
                                    );
                                }
                            } else if selected == 2 {
                                a.toggle_island_visibility(true);
                            } else if !command.is_empty() {
                                a.request(json!({"version":1,"command":command}));
                            }
                        }
                    } else if lparam.0 as u32 == WM_LBUTTONDBLCLK {
                        a.request(json!({"version":1,"command":"expand"}));
                    }
                    return LRESULT(0);
                }
                WM_CLOSE => {
                    a.shared_widget_data.flush();

                    App::terminate_child(&mut a.center_process);
                    a.bottom_osd.clear();
                    a.osd.uninstall();
                    let _ = a.timers.persist();
                    let _ = a.rules.persist_usage();
                    let _ = WTSUnRegisterSessionNotification(hwnd);
                    let _ = UnregisterHotKey(Some(hwnd), 1);
                    let _ = DestroyWindow(hwnd);
                    return LRESULT(0);
                }
                WM_DESTROY => {
                    let mut icon = NOTIFYICONDATAW {
                        cbSize: std::mem::size_of::<NOTIFYICONDATAW>() as u32,
                        hWnd: hwnd,
                        uID: 1,
                        ..Default::default()
                    };
                    let _ = Shell_NotifyIconW(NIM_DELETE, &mut icon);
                    if let Some(b) = &a.backend {
                        b.close();
                    }
                    PostQuitMessage(0);
                    return LRESULT(0);
                }
                _ => {}
            }
        }
    }
    DefWindowProcW(hwnd, msg, wparam, lparam)
}
fn font_base() -> PathBuf {
    let exe = std::env::current_exe().unwrap();
    let base = exe.parent().unwrap();
    if base.join("Assets/Fonts/NotoSansSC.ttf").exists() {
        return base.into();
    }
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../../..")
}
unsafe fn create(a: &mut App, owner: *const RefCell<App>, hidden: bool) -> Result<()> {
    shell::ensure_per_monitor_dpi_awareness();
    CoInitializeEx(None, COINIT_APARTMENTTHREADED).ok()?;
    a.volume.refresh(true);
    a.transparent = windows::UI::ViewManagement::UISettings::new()
        .and_then(|s| s.AdvancedEffectsEnabled())
        .unwrap_or(false);
    let instance = GetModuleHandleW(None)?;
    let class = w!("LyricIsland.Native.DirectComposition.v1");
    let wc = WNDCLASSW {
        lpfnWndProc: Some(wndproc),
        hInstance: instance.into(),
        lpszClassName: class,
        hCursor: LoadCursorW(None, IDC_ARROW)?,
        ..Default::default()
    };
    RegisterClassW(&wc);
    let visual_class = w!("LyricIsland.Native.Visual.v1");
    let visual_wc = WNDCLASSW {
        lpfnWndProc: Some(visual_wndproc),
        hInstance: instance.into(),
        lpszClassName: visual_class,
        ..Default::default()
    };
    RegisterClassW(&visual_wc);
    let level = window_level::creation_style(a.effective_topmost());
    let visual = CreateWindowExW(
        WS_EX_TOOLWINDOW
            | WS_EX_NOACTIVATE
            | WS_EX_LAYERED
            | WS_EX_TRANSPARENT
            | WS_EX_NOREDIRECTIONBITMAP
            | level,
        visual_class,
        w!("DotIsle · Visual"),
        WS_POPUP,
        0,
        0,
        388,
        264,
        None,
        None,
        Some(instance.into()),
        None,
    )?;
    a.visual_hwnd = visual;
    SetLayeredWindowAttributes(visual, COLORREF(0), 255, LWA_ALPHA)?;
    let hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP | level,
        class,
        w!("DotIsle · Native"),
        WS_POPUP,
        0,
        0,
        388,
        264,
        Some(visual),
        None,
        Some(instance.into()),
        Some(owner as _),
    )?;
    a.hwnd = hwnd;
    a.devices.register(hwnd);
    a.apply_osd();
    let _ = WINDOW.set(hwnd.0 as isize);
    let _ = WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION);
    if !a.demo {
        if let Err(e) = a.register_hotkey() {
            a.error = Some(e);
        }
    }
    a.rules
        .baseline_now(a.foreground.path.clone().as_deref(), a.foreground.segment);
    a.poll_island_visibility(true)?;
    a.position()?;
    // Repair a stale Run entry: the launcher may have moved or a previous version registered
    // its extracted runtime path, which dies on the next update.
    if !a.demo
        && !std::env::var("LYRICISLAND_TEST_PIPE")
            .is_ok_and(|p| p.starts_with("LyricIsland.Settings.test."))
        && a.flag("AutoStart", true)
    {
        let _ = a.apply_startup();
    }
    if a.island_suppressed() {
        return Ok(());
    }
    if !hidden {
        window_level::apply(visual, hwnd, a.effective_topmost(), true)?;
        // Reapply after initialization yields to the first message-pump turn, too.
        PostMessageW(Some(hwnd), WM_APPLY_WINDOW_LEVEL, WPARAM(0), LPARAM(0))?;
    } else if a.taskbar_always_show() {
        a.display_wanted = true;
        a.opacity = 1.;
        a.fade_to = 1.;
        window_level::apply(visual, hwnd, true, true)?;
        PostMessageW(Some(hwnd), WM_APPLY_WINDOW_LEVEL, WPARAM(0), LPARAM(0))?;
    }
    Ok(())
}
unsafe fn tray(a: &App) -> Result<()> {
    let path = a
        .base
        .join("Assets/LyricIsland-v3.ico")
        .to_string_lossy()
        .encode_utf16()
        .chain(Some(0))
        .collect::<Vec<_>>();
    let icon = LoadImageW(
        None,
        PCWSTR(path.as_ptr()),
        IMAGE_ICON,
        0,
        0,
        LR_LOADFROMFILE | LR_DEFAULTSIZE,
    )
    .ok()
    .map(|i| HICON(i.0))
    .unwrap_or(LoadIconW(None, IDI_APPLICATION)?);
    let mut nid = NOTIFYICONDATAW {
        cbSize: std::mem::size_of::<NOTIFYICONDATAW>() as u32,
        hWnd: a.hwnd,
        uID: 1,
        uFlags: NIF_MESSAGE | NIF_ICON | NIF_TIP,
        uCallbackMessage: WM_TRAY,
        hIcon: icon,
        ..Default::default()
    };
    let tip = format!("DotIsle · 点屿 {}", DISPLAY_VERSION)
        .encode_utf16()
        .collect::<Vec<_>>();
    let tip = &tip[..tip.len().min(127)];
    nid.szTip[..tip.len()].copy_from_slice(&tip);
    let _ = Shell_NotifyIconW(NIM_ADD, &nid);
    Ok(())
}
fn traces(directory: &Path) -> std::result::Result<(), Box<dyn std::error::Error>> {
    std::fs::create_dir_all(directory)?;
    let mut cases = vec![];
    let tag = "Fluid";
    for damping in [10., 30., 2. * (420_f64 * 0.8).sqrt(), 80.] {
        let mut o = Options::default();
        o.spring.damping = damping;
        for expanded in [true, false] {
            let t = Transition::new(
                expanded,
                if expanded {
                    Frame::hidden(o)
                } else {
                    Frame::expanded()
                },
                o,
                Frame::default(),
                false,
            );
            for ms in (0..=1400).step_by(5) {
                cases.push(json!({"style":tag,"damping":damping,"expanded":expanded,"time":ms,"sample":t.sample(ms as f64),"velocity":t.velocity(ms as f64)}));
            }
            for ms in [40., 90., 180., 320.] {
                let rev = Transition::new(!expanded, t.sample(ms), o, t.velocity(ms), false);
                for after in [0., 1., 20., 80., 180., 400.] {
                    cases.push(json!({"style":tag,"damping":damping,"expanded":!expanded,"reverseAt":ms,"time":after,"sample":rev.sample(after),"velocity":rev.velocity(after)}));
                }
            }
        }
    }
    std::fs::write(
        directory.join("native-motion.json"),
        serde_json::to_vec(&cases)?,
    )?;
    Ok(())
}
unsafe fn preview(
    a: &mut App,
    directory: &Path,
) -> std::result::Result<(), Box<dyn std::error::Error>> {
    std::fs::create_dir_all(directory)?;
    a.renderer = None;
    a.renderer = Some(Renderer::new(
        a.visual_hwnd,
        a.layout.host.w as u32,
        a.layout.host.h as u32,
        96.,
        &a.base.join("Assets/Fonts/NotoSansSC.ttf"),
    )?);
    a.poll();
    a.opacity = 1.;
    let o = a.options();
    for (name, expanded, count) in [("opening", true, 48), ("closing", false, 44)] {
        let t = Transition::new(
            expanded,
            if expanded {
                Frame::hidden(o)
            } else {
                Frame::expanded()
            },
            o,
            Frame::default(),
            false,
        );
        a.transition = Some(t);
        a.expanded = expanded;
        for i in 0..count {
            let ms = i as f64 * 20.;
            if ms > t.duration_ms + 20. {
                break;
            }
            a.frame = t.sample(ms);
            let mut renderer = a.renderer.take().unwrap();
            let mut scene = a.scene();
            scene.time_ms = 0.;
            scene.lyric_age_ms = 1000.;
            scene.cover_opacity = 1.;
            scene.progress = 83. / 236.;
            let mut activity = motion::Activity::new();
            activity.retarget(true, 0., true);
            scene.activity_scales = activity.sample(330. + ms, true).0;
            scene.activity_opacity = 0.9;
            renderer.render(&scene, false)?;
            let file = format!("{name}-fluid-{:03}ms.png", i * 20);
            renderer.snapshot(&directory.join(file))?;
            a.renderer = Some(renderer);
        }
    }
    traces(directory)?;
    Ok(())
}
unsafe fn wellness_preview(a: &mut App, directory: &Path) -> std::result::Result<(), Box<dyn std::error::Error>> {
    use reminder_plugins::Kind::{Stand, Water};
    std::fs::create_dir_all(directory)?;
    a.opacity = 1.;
    a.layout = Layout::new(304.);
    a.layout.set_compact(304., 40.);
    a.layout.host.h = 220.;
    let mut renderer = a.renderer.take().ok_or("missing preview renderer")?;
    use capsule_alert::Alert;
    let mut weather = Alert::new(
        "weather:preview:rain".into(),
        "Rain",
        "上海 · 即将降雨".into(),
        "15:40–16:20 · 小时预报".into(),
    );
    weather.trailing = "16°C".into();
    weather.width = 440.;
    weather.height = 104.;
    let device_ok = Alert::device("preview-buds", "Headphones", "AirPods Pro", true, Some(92), false);
    let device_low = Alert::device("preview-mouse", "Mouse", "MX Master 3S", true, Some(12), true);
    let otp = Alert::verification("preview-mail", "阿里云 邮箱验证码", "849206".into());
    let mut otp_copied = Alert::verification("preview-mail-copied", "阿里云 邮箱验证码", "849206".into());
    otp_copied.detail = "验证码已写入剪贴板".into();
    let message = Alert::message("WeChat", "微信", None);
    let previews = [
        (Alert::wellness(Water).with_hydration(reminder_plugins::Hydration{goal_ml:2000,serving_ml:250,drank_ml:750}), "hydration"),
        (Alert::wellness(Stand), "sedentary"),
        (weather, "weather-rain"),
        (device_ok, "device-connected"),
        (device_low, "device-low-battery"),
        (otp, "otp-input"),
        (otp_copied, "otp-copied"),
        (message, "message-privacy"),
        (Alert::quota("preview", "Command Code", [Some(12.), None], [20, 10]), "quota-low"),
        (Alert::relay_balance("relay-preview", "New API 中转站", ai_quota::RelayBalance {amount:0.72,currency:ai_quota::RelayUnit::Usd,key:true}), "relay-balance"),
        (Alert::relay_balance("relay-preview-cny", "Sub2API 中转站", ai_quota::RelayBalance {amount:0.68,currency:ai_quota::RelayUnit::Cny,key:false}), "relay-balance-cny"),
    ];
    let osd_previews = [
        (crate::notifications::Notice { app_id: "LyricIsland.System.Caps".into(), app_name: String::new(), title: "大写锁定".into(), body: "已开启".into(), icon: None, source_id: None }, "osd-caps"),
        (crate::notifications::Notice { app_id: "LyricIsland.System.Mic".into(), app_name: String::new(), title: "麦克风".into(), body: "已静音".into(), icon: None, source_id: None }, "osd-mic-muted"),
    ];
    // The handoff is a 2x reference; render both the standard 96 DPI and the
    // 192 DPI evidence so layout and optical details can be compared directly.
    for (dpi, suffix) in [(96., ""), (192., "@192")] {
        let scale = dpi / 96.;
        renderer.resize((a.layout.host.w * scale) as u32, (a.layout.host.h * scale) as u32, dpi as f32);
        a.banner = crate::banner::Banner::default();
        a.osd_banner = crate::banner::Banner::default();
        for (alert, name) in &previews {
            a.alerts = capsule_alert::Hub::default();
            a.alerts.enqueue(alert.clone());
            let (base, radius) = a.shape();
            let now = a.start.elapsed().as_secs_f64();
            let _ = a.alerts.begin_at(base, radius, a.layout.host, base.y, now - 0.75, false, false);
            let mut scene = a.scene();
            scene.layout_scale = scale;
            scene.animate = false;
            renderer.render(&scene, false)?;
            renderer.snapshot(&directory.join(format!("{name}{suffix}.png")))?;
        }
        for (notice, name) in &osd_previews {
            a.alerts = capsule_alert::Hub::default();
            a.osd_banner = crate::banner::Banner::default();
            let (base, radius) = a.shape();
            a.osd_banner.show_compact(notice.clone(), base, radius, a.layout.host.w, a.start.elapsed().as_secs_f64() - 0.75, false);
            let mut scene = a.scene();
            scene.layout_scale = scale;
            scene.animate = false;
            renderer.render(&scene, false)?;
            renderer.snapshot(&directory.join(format!("{name}{suffix}.png")))?;
        }
    }
    // Keep an explicit fixture proving the original LightField popup shading
    // remains a separate material instead of being folded into the Acrylic shell.
    a.settings["PopupMaterial"] = serde_json::json!("LightField");
    a.banner = crate::banner::Banner::default();
    a.osd_banner = crate::banner::Banner::default();
    renderer.resize((a.layout.host.w * 2.) as u32, (a.layout.host.h * 2.) as u32, 192.);
    a.alerts = capsule_alert::Hub::default();
    a.alerts.enqueue(previews[0].0.clone());
    let (base, radius) = a.shape();
    let _ = a.alerts.begin_at(base, radius, a.layout.host, base.y, a.start.elapsed().as_secs_f64() - 0.75, false, false);
    let mut scene = a.scene();
    scene.layout_scale = 2.;
    scene.animate = false;
    renderer.render(&scene, false)?;
    renderer.snapshot(&directory.join("hydration-lightfield@192.png"))?;
    a.settings["PopupMaterial"] = serde_json::json!("SmokedCrystal");
    Ok(())
}

/// Deterministic capture through the real taskbar-mode `render_top_popup`
/// entry point, with the dynamic host (card + entry travel + double shadow).
unsafe fn top_popup_preview(a: &mut App, directory: &Path) -> std::result::Result<(), Box<dyn std::error::Error>> {
    use capsule_alert::Alert;
    use reminder_plugins::Kind;
    std::fs::create_dir_all(directory)?;
    a.opacity = 1.;
    let mut renderer = a.renderer.take().ok_or("missing preview renderer")?;
    renderer.set_material_theme(&renderer::MaterialTheme::new(renderer::Material::SmokedCrystal, false))?;
    let previews = [
        (Alert::wellness(Kind::Water).with_hydration(reminder_plugins::Hydration{goal_ml:2000,serving_ml:250,drank_ml:750}), "hydration", 80.),
        (Alert::wellness(Kind::Stand), "sedentary", 80.),
        (Alert::quota("preview", "Command Code", [Some(12.), None], [20, 10]), "quota-low", 124.),
        (Alert::relay_balance("relay-preview", "New API", ai_quota::RelayBalance {amount:0.72,currency:ai_quota::RelayUnit::Usd,key:true}), "relay-balance", 124.),
        (Alert::verification("preview-mail", "阿里云 · 邮箱验证码", "849206".into()), "otp-input", 80.),
        (Alert::message("Feishu", "飞书", None), "private-message", 70.),
        (Alert::device("preview-buds", "Headphones", "AirPods Pro", true, Some(92), false), "device-connected", 64.),
    ];
    let work_w = 696.;
    for (dpi, suffix) in [(96., ""), (192., "@192")] {
        let scale = dpi / 96.;
        for (alert, name, height) in &previews {
            assert!((alert.height - height).abs() < 0.01, "{name} fixture height drifted");
            let plan = top_popup::plan_card(work_w, alert.width, alert.height);
            renderer.resize((plan.host_w * scale) as u32, (plan.host_h * scale) as u32, dpi as f32);
            renderer.render_top_popup(
                None,
                Some(alert),
                None,
                plan.card,
                plan.radius,
                1.,
                crate::surface::Surface::expanded(renderer::Material::SmokedCrystal, false),
                false,
            )?;
            renderer.snapshot(&directory.join(format!("top-popup-{name}{suffix}.png")))?;
        }
    }
    // Visibly exercise the same entry point with Windows high contrast on.
    let plan = top_popup::plan_card(work_w, previews[0].0.width, previews[0].0.height);
    renderer.resize((plan.host_w * 2.) as u32, (plan.host_h * 2.) as u32, 192.);
    renderer.render_top_popup(
        None,
        Some(&previews[0].0),
        None,
        plan.card,
        plan.radius,
        1.,
        crate::surface::Surface::expanded(renderer::Material::SmokedCrystal, false).with_high_contrast(true),
        false,
    )?;
    renderer.snapshot(&directory.join("top-popup-hydration-high-contrast@192.png"))?;
    let narrow = top_popup::plan_card(336., crate::verification_code::WIDTH, crate::verification_code::HEIGHT);
    let otp = Alert::verification("preview-narrow", "登录验证 · 需要保留前导零的验证码", "004278".into());
    for (material, name) in [(renderer::Material::SmokedCrystal, "smoked-crystal"), (renderer::Material::LightField, "lightfield"), (renderer::Material::AcrylicClassic, "acrylic-classic")] {
        renderer.set_material_theme(&renderer::MaterialTheme::new(material, false))?;
        renderer.resize((narrow.host_w * 2.) as u32, (narrow.host_h * 2.) as u32, 192.);
        renderer.render_top_popup(None, Some(&otp), None, narrow.card, narrow.radius, 1., crate::surface::Surface::expanded(material, false), false)?;
        renderer.snapshot(&directory.join(format!("top-popup-otp-narrow-{name}@192.png")))?;
    }
    a.renderer = Some(renderer);
    Ok(())
}

/// One-by-one capture of every island popup copy layout through the real
/// painters. Each frame also records the exact box every text draw used, so the
/// centering audit can compare the painted text block with the visible shell
/// instead of re-deriving the layout by hand. Writes `report.json` next to the
/// PNGs; no production code path enables the text probe.
unsafe fn popup_center_preview(a: &mut App, directory: &Path) -> std::result::Result<(), Box<dyn std::error::Error>> {
    use capsule_alert::Alert;
    use notifications::Notice;
    use reminder_plugins::{Hydration, Kind};
    std::fs::create_dir_all(directory)?;
    a.opacity = 1.;
    a.held = false;
    a.snapshot = serde_json::json!({"track":null,"isPlaying":false});
    a.layout = Layout::new(260.);
    // 生产实例 host 宽 484：404/432 卡片都按真实尺寸入岛，432 问候卡不再被夹到 420。
    a.layout.reserve_compact(436.);
    a.layout.host.h = 304.;
    a.frame = Frame::hidden(a.options());
    a.settings["PopupMaterial"] = serde_json::json!("SmokedCrystal");
    let mut renderer = a.renderer.take().ok_or("missing preview renderer")?;
    renderer.set_material_theme(&renderer::MaterialTheme::new(renderer::Material::SmokedCrystal, false))?;
    renderer.set_text_probe(true);
    let surface = || crate::surface::Surface::expanded(renderer::Material::SmokedCrystal, false);
    let probe = |texts: Vec<renderer::TextProbe>| -> serde_json::Value {
        serde_json::Value::Array(
            texts
                .into_iter()
                .map(|t| {
                    serde_json::json!({
                        "text": t.text,
                        "rect": [t.rect.x, t.rect.y, t.rect.w, t.rect.h],
                        "size": t.size,
                        "weight": t.weight,
                        "align": t.align,
                        "width": t.width,
                        "baseline": t.baseline,
                    })
                })
                .collect(),
        )
    };
    let draws = |items: Vec<renderer::DrawProbe>| -> serde_json::Value {
        serde_json::Value::Array(
            items
                .into_iter()
                .map(|d| {
                    serde_json::json!({
                        "kind": d.kind,
                        "rect": [d.rect.x, d.rect.y, d.rect.w, d.rect.h],
                        "color": d.color,
                    })
                })
                .collect(),
        )
    };

    let mut weather_rain = Alert::new(
        "weather:preview:rain".into(),
        "Rain",
        "上海 · 即将降雨".into(),
        "15:40–16:20 · 小时预报".into(),
    );
    weather_rain.trailing = "16°C".into();
    weather_rain.width = 404.;
    weather_rain.height = 92.;
    let mut weather_snow = Alert::new(
        "weather:preview:snow".into(),
        "Snow",
        "上海 · 即将降雪".into(),
        "09:00–10:00 · 小时预报".into(),
    );
    weather_snow.trailing = "-3°C".into();
    weather_snow.width = 404.;
    weather_snow.height = 92.;
    let mut greeting = Alert::new(
        "greeting:preview".into(),
        "Sun",
        "下午好".into(),
        "昨日用机 3 小时 12 分\n上海 · 多云 18° · 12°–21°".into(),
    );
    greeting.width = 432.;
    greeting.height = 104.;
    let mut plain_detail = Alert::new(
        "plain-detail:preview".into(),
        "Sun",
        "专注已开始".into(),
        "25 分钟后提醒你休息".into(),
    );
    plain_detail.width = 404.;
    plain_detail.height = 92.;
    let mut plain_title = Alert::new(
        "plain-title:preview".into(),
        "Sun",
        "设备已连接".into(),
        String::new(),
    );
    plain_title.width = 404.;
    plain_title.height = 92.;
    let alerts: Vec<(Alert, &str)> = vec![
        (weather_rain, "weather-rain"),
        (weather_snow, "weather-snow"),
        (greeting, "greeting"),
        (Alert::message("WeChat", "微信", None), "message-privacy"),
        (Alert::device("preview-buds", "Headphones", "AirPods Pro", true, Some(92), false), "device-connected"),
        (Alert::device("preview-mouse", "Mouse", "MX Master 3S", true, Some(12), true), "device-low-battery"),
        (Alert::wellness(Kind::Stand), "wellness-stand"),
        (
            Alert::wellness(Kind::Water).with_hydration(Hydration { goal_ml: 2000, serving_ml: 250, drank_ml: 750 }),
            "wellness-hydration",
        ),
        (Alert::quota("preview", "Command Code", [Some(12.), None], [20, 10]), "quota-low"),
        (
            Alert::relay_balance("relay-preview", "New API", ai_quota::RelayBalance { amount: 0.72, currency: ai_quota::RelayUnit::Usd, key: true }),
            "relay-balance",
        ),
        (Alert::verification("preview-mail", "阿里云 · 邮箱验证码", "849206".into()), "verification"),
        (plain_detail, "plain-detail"),
        (plain_title, "plain-title"),
    ];
    let notices: Vec<(Notice, &str)> = vec![
        (
            Notice {
                app_id: "WeChat".into(),
                app_name: "微信".into(),
                title: "小陈".into(),
                body: "晚点一起吃饭吗？我订了江边那家店，七点见。".into(),
                ..Default::default()
            },
            "notice-chat",
        ),
        (
            Notice {
                app_id: "LyricIsland.System.Download".into(),
                app_name: "下载".into(),
                title: "下载完成".into(),
                body: "DotIsle-5.5.6.zip 已保存到下载文件夹".into(),
                ..Default::default()
            },
            "notice-short",
        ),
        (
            Notice {
                app_id: "LyricIsland.System.Info".into(),
                app_name: "系统".into(),
                title: "已切换到省电模式".into(),
                body: String::new(),
                ..Default::default()
            },
            "notice-title-only",
        ),
    ];
    let osds: Vec<(Notice, &str)> = vec![
        (
            Notice {
                app_id: "LyricIsland.System.Caps".into(),
                title: "大写锁定".into(),
                body: "已开启".into(),
                ..Default::default()
            },
            "osd-caps",
        ),
        (
            Notice {
                app_id: "LyricIsland.System.Mic".into(),
                title: "麦克风".into(),
                body: "已静音".into(),
                ..Default::default()
            },
            "osd-mic-muted",
        ),
        (
            Notice {
                app_id: "LyricIsland.Greeting".into(),
                title: "下午好".into(),
                body: "点屿已就绪".into(),
                ..Default::default()
            },
            "osd-greeting",
        ),
    ];

    let mut entries: Vec<serde_json::Value> = Vec::new();
    let mut record = |name: String,
                      surface_name: &str,
                      dpi: f64,
                      scale: f64,
                      card: Rect,
                      texts: Vec<renderer::TextProbe>,
                      shapes: Vec<renderer::DrawProbe>| {
        entries.push(serde_json::json!({
            "name": name,
            "surface": surface_name,
            "dpi": dpi,
            "scale": scale,
            "card": [card.x, card.y, card.w, card.h],
            "texts": probe(texts),
            "draws": draws(shapes),
        }));
    };

    for (dpi, suffix) in [(96., ""), (192., "@192")] {
        let scale = dpi / 96.;
        // Island banner (normal, non-taskbar island mode).
        for (alert, name) in &alerts {
            a.banner = banner::Banner::default();
            a.osd_banner = banner::Banner::default();
            a.alerts = capsule_alert::Hub::default();
            a.alerts.enqueue(alert.clone());
            let (base, radius) = a.shape();
            let _ = a.alerts.begin_at(base, radius, a.layout.host, base.y, 0., false, false);
            let mut scene = a.scene();
            scene.animate = false;
            scene.layout_scale = scale;
            let card = scene.alert_rect;
            renderer.resize((a.layout.host.w * scale) as u32, (a.layout.host.h * scale) as u32, dpi as f32);
            renderer.render(&scene, false)?;
            renderer.snapshot(&directory.join(format!("island-alert-{name}{suffix}.png")))?;
            record(format!("island-alert-{name}{suffix}"), "island", dpi, scale, card, renderer.take_text_probe(), renderer.take_draw_probe());
        }
        for (notice, name) in &notices {
            a.banner = banner::Banner::default();
            a.osd_banner = banner::Banner::default();
            a.alerts = capsule_alert::Hub::default();
            let (base, radius) = a.shape();
            a.banner.show(notice.clone(), base, radius, a.layout.host.w, 92., 0., false);
            let mut scene = a.scene();
            scene.animate = false;
            scene.layout_scale = scale;
            let card = scene.notification_rect;
            renderer.resize((a.layout.host.w * scale) as u32, (a.layout.host.h * scale) as u32, dpi as f32);
            renderer.render(&scene, false)?;
            renderer.snapshot(&directory.join(format!("island-{name}{suffix}.png")))?;
            record(format!("island-{name}{suffix}"), "island", dpi, scale, card, renderer.take_text_probe(), renderer.take_draw_probe());
        }
        for (notice, name) in &osds {
            a.banner = banner::Banner::default();
            a.osd_banner = banner::Banner::default();
            a.alerts = capsule_alert::Hub::default();
            let (base, radius) = a.shape();
            a.osd_banner.show_compact(notice.clone(), base, radius, a.layout.host.w, 0., false);
            let mut scene = a.scene();
            scene.animate = false;
            scene.layout_scale = scale;
            let card = scene.osd_rect;
            renderer.resize((a.layout.host.w * scale) as u32, (a.layout.host.h * scale) as u32, dpi as f32);
            renderer.render(&scene, false)?;
            renderer.snapshot(&directory.join(format!("island-{name}{suffix}.png")))?;
            record(format!("island-{name}{suffix}"), "island", dpi, scale, card, renderer.take_text_probe(), renderer.take_draw_probe());
        }
        // Taskbar-mode independent top popup: same painters, host-sized shell.
        for (alert, name) in &alerts {
            let plan = top_popup::plan_card(696., alert.width, alert.height);
            renderer.resize((plan.host_w * scale) as u32, (plan.host_h * scale) as u32, dpi as f32);
            renderer.render_top_popup(None, Some(alert), None, plan.card, plan.radius, 1., surface(), false)?;
            renderer.snapshot(&directory.join(format!("top-{name}{suffix}.png")))?;
            record(format!("top-{name}{suffix}"), "top-popup", dpi, scale, plan.card, renderer.take_text_probe(), renderer.take_draw_probe());
        }
        for (notice, name) in &notices {
            let plan = top_popup::plan_card(696., banner::NOTICE_WIDTH, 92.);
            renderer.resize((plan.host_w * scale) as u32, (plan.host_h * scale) as u32, dpi as f32);
            renderer.render_top_popup(Some(notice), None, None, plan.card, plan.radius, 1., surface(), false)?;
            renderer.snapshot(&directory.join(format!("top-{name}{suffix}.png")))?;
            record(format!("top-{name}{suffix}"), "top-popup", dpi, scale, plan.card, renderer.take_text_probe(), renderer.take_draw_probe());
        }
        for (notice, name) in &osds {
            let plan = top_popup::plan_card(696., 220., 44.);
            renderer.resize((plan.host_w * scale) as u32, (plan.host_h * scale) as u32, dpi as f32);
            renderer.render_top_popup(None, None, Some(notice), plan.card, plan.radius, 1., surface(), false)?;
            renderer.snapshot(&directory.join(format!("top-{name}{suffix}.png")))?;
            record(format!("top-{name}{suffix}"), "top-popup", dpi, scale, plan.card, renderer.take_text_probe(), renderer.take_draw_probe());
        }
        // Bottom OSD overlay (fixed 272 x 80 host, 240 x 44 card).
        for (notice, name) in &osds {
            renderer.resize((272. * scale) as u32, (80. * scale) as u32, dpi as f32);
            renderer.render_bottom_osd(notice, 1., 0., surface(), false)?;
            renderer.snapshot(&directory.join(format!("bottom-{name}{suffix}.png")))?;
            record(format!("bottom-{name}{suffix}"), "bottom-osd", dpi, scale, Rect::new(16., 12., 240., 44.), renderer.take_text_probe(), renderer.take_draw_probe());
        }
    }
    renderer.set_text_probe(false);
    std::fs::write(
        directory.join("report.json"),
        serde_json::to_vec_pretty(&serde_json::json!({"entries": entries}))?,
    )?;
    a.renderer = Some(renderer);
    Ok(())
}

unsafe fn agent_preview(a: &mut App, directory: &Path) -> std::result::Result<(), Box<dyn std::error::Error>> { unsafe {
    use agent_island::{Agent, Question, Prompt, Tile, TileKind};
    std::fs::create_dir_all(directory)?;
    a.renderer=None;
    a.opacity=1.;
    a.agent = Some(Box::default());
    a.selected=agent_island::ID.into();
    a.panel=Some(activities::Panel{kind:agent_island::KIND,..Default::default()});
    a.agent_view_mut().tiles=vec![
        Tile{kind:TileKind::Agent(Agent::Codex),hour:Some(18.),week:Some(59.),wallet:vec![],token_quota:None,antigravity:None},
        Tile{kind:TileKind::Agent(Agent::Claude),hour:Some(77.),week:None,wallet:vec![],token_quota:None,antigravity:None},
        Tile{kind:TileKind::Agent(Agent::ZCode),hour:None,week:None,wallet:vec![],token_quota:Some(ai_quota::TokenQuota { remaining: 1_200_000, total: 2_000_000 }),antigravity:None},
        Tile{kind:TileKind::Agent(Agent::Cursor),hour:None,week:Some(61.),wallet:vec![],token_quota:None,antigravity:None},
        Tile{kind:TileKind::Agent(Agent::Harness),hour:None,week:None,wallet:vec!["¥32.80".into(),"$4.20".into()],token_quota:None,antigravity:None},
    ];
    a.layout=Layout::new(400.);
    a.layout.reserve_compact(a.agent_view().compact_width());
    a.layout.set_compact(a.agent_view().compact_width(),40.);
    a.layout.host.h=400.;
    let dpi=144.; let scale=dpi/96.;
    let mut renderer=Renderer::new(a.visual_hwnd,(a.layout.host.w*scale) as u32,(a.layout.host.h*scale) as u32,dpi as f32,&a.base.join("Assets/Fonts/NotoSansSC.ttf"))?;
    for (name, compact, zcode_hour) in [
        ("agent-compact", true, None),
        ("agent-quota", false, None),
        ("zcode-window-compact", true, Some(0.)),
        ("zcode-window-quota", false, Some(0.)),
        ("agent-reply", false, None),
    ] {
        if let Some(tile) = a.agent_view_mut().tiles.iter_mut().find(|tile| tile.agent() == Some(Agent::ZCode)) {
            tile.hour = zcode_hour;
        }
        if name=="agent-reply" {
            a.agent_view_mut().set_prompt(Some(Prompt{token:0,questions:vec![Question{id:"qa".into(),text:"你希望先检查额度数据，还是先验证灵动岛布局？".into(),labels:vec!["先检查额度数据".into(),"先验证灵动岛布局".into()],custom:true,multi:false}]}));
            a.agent_view_mut().choose(1);
        }
        a.layout.card.h=a.card_height();
        let mut scene=a.scene();
        scene.frame = if compact { Frame::hidden(a.options()) } else { Frame::expanded() };
        scene.layout_scale=scale;
        scene.opacity=1.;
        scene.animate=false;
        renderer.render(&scene,false)?;
        renderer.snapshot(&directory.join(format!("{name}.png")))?;
    }
    a.agent_view_mut().set_prompt(None);
    a.agent_view_mut().tiles[1] = Tile { kind:TileKind::Agent(Agent::Antigravity), hour:Some(83.), week:Some(61.),
        wallet:vec![], token_quota:None, antigravity:Some(ai_quota::antigravity::Windows { gemini:[Some(83.),Some(61.)], shared:[Some(17.),Some(0.)] }) };
    for (name, compact) in [("antigravity-compact", true), ("antigravity-quota", false)] {
        a.layout.card.h=a.card_height();
        let mut scene=a.scene();
        scene.frame=if compact { Frame::hidden(a.options()) } else { Frame::expanded() };
        scene.layout_scale=scale; scene.opacity=1.; scene.animate=false;
        renderer.render(&scene,false)?;
        renderer.snapshot(&directory.join(format!("{name}.png")))?;
    }
    a.agent_view_mut().tiles = vec![Tile {
        kind: TileKind::Source { id:"preview".into(), name:"工作中转站".into(), trigger:Some(Agent::Cursor), balance:true },
        hour:None, week:None, wallet:vec!["账户余额 US$4.20".into()], token_quota:None, antigravity:None,
    }, Tile { kind:TileKind::Agent(Agent::Cursor), hour:None, week:Some(61.), wallet:vec![], token_quota:None, antigravity:None }];
    a.components = vec!["music".into(), agent_island::ID.into()];
    a.layout.set_compact(258.,40.);
    for (name, count) in [("quota-satellite-multi", 2), ("quota-satellite-single", 1)] {
        a.agent_view_mut().tiles.truncate(count);
        a.selected="music".into();
        a.panel=None;
        let mut scene=a.scene();
        scene.frame=Frame::hidden(a.options());
        scene.layout_scale=scale;
        scene.opacity=1.;
        scene.animate=false;
        renderer.render(&scene,false)?;
        renderer.snapshot(&directory.join(format!("{name}.png")))?;
    }
    Ok(())
}}
/// 虚构 demo 额度瓦片：Command Code / Claude / Gemini 三组按任务给定，其余只用于凑出多页。
/// 预览专用，绝不读取主人真实账号或密钥。
fn demo_quota_tiles() -> Vec<agent_island::Tile> {
    use agent_island::{Agent, Tile, TileKind};
    let quota = |agent: Agent, hour: f64, week: f64| Tile {
        kind: TileKind::Agent(agent),
        hour: Some(hour),
        week: Some(week),
        wallet: Vec::new(),
        token_quota: None,
        antigravity: None,
    };
    vec![
        quota(Agent::CommandCode, 12., 40.),
        quota(Agent::Claude, 62., 80.),
        quota(Agent::Cursor, 45., 25.),
        quota(Agent::Kimi, 78., 52.),
        Tile {
            kind: TileKind::Agent(Agent::Antigravity),
            hour: Some(88.),
            week: Some(30.),
            wallet: Vec::new(),
            token_quota: None,
            antigravity: Some(ai_quota::antigravity::Windows {
                gemini: [Some(88.), Some(30.)],
                shared: [Some(17.), Some(0.)],
            }),
        },
    ]
}
/// 离线证据：AI 额度展开卡（Tier L 404 × 168）注入虚构 demo 额度数据，逐状态渲染
/// 单瓦片、多瓦片同页与多页 ‹ › 翻页。只改预览数据，不触碰真实额度采集/查询逻辑。
unsafe fn agent_card_preview(a: &mut App, directory: &Path) -> std::result::Result<(), Box<dyn std::error::Error>> { unsafe {
    use agent_island::Tile;
    std::fs::create_dir_all(directory)?;
    a.opacity = 1.;
    a.expanded = true;
    a.held = true;
    a.frame = Frame::expanded();
    a.transition = None;
    a.settings["IslandSizeMode"] = json!("Classic");
    a.settings["IslandMaterial"] = json!("LightField");
    a.settings["DynamicColorHighContrast"] = json!(false);
    a.agent = Some(Box::default());
    a.selected = agent_island::ID.into();
    a.panel = Some(activities::Panel { kind: agent_island::KIND, ..Default::default() });
    let w = a.card_width();
    let h = a.card_height();
    a.layout.card.w = w;
    a.layout.card.h = h;
    a.layout.card.x = (a.layout.host.w - w) / 2.;
    a.layout.host.h = a.layout.host.h.max(
        a.layout.card.y + h + lyric_core::island_layout::DRAG_BOTTOM_MARGIN,
    );
    let many = demo_quota_tiles();
    let cases: [(&str, &[Tile], usize); 5] = [
        ("agent-card-single", &many[..1], 0),
        ("agent-card-multi-page1of1", &many[..2], 0),
        ("agent-card-multi-page1of3", &many[..], 0),
        ("agent-card-multi-page2of3", &many[..], 1),
        ("agent-card-multi-page3of3", &many[..], 2),
    ];
    let dpi = 192.;
    let scale = dpi / 96.;
    let mut renderer = a.renderer.take().ok_or("renderer unavailable")?;
    renderer.resize(
        (a.layout.host.w * scale).ceil() as u32,
        (a.layout.host.h * scale).ceil() as u32,
        dpi as f32,
    );
    for (name, tiles, page) in cases {
        a.agent_view_mut().tiles = tiles.to_vec();
        let current = a.agent_view().quota_page();
        a.agent_view_mut().move_quota_page(-(current as isize));
        a.agent_view_mut().move_quota_page(page as isize);
        let mut scene = a.scene();
        scene.layout_scale = scale;
        scene.opacity = 1.;
        scene.animate = false;
        scene.time_ms = 900.;
        renderer.render(&scene, false)?;
        renderer.snapshot(&directory.join(format!("{name}@192.png")))?;
    }
    std::fs::write(
        directory.join("agent-card.json"),
        serde_json::to_vec_pretty(&json!({
            "tier": "L",
            "card": { "w": w, "h": h },
            "dpi": dpi,
            "scale": scale,
            "demo_quota": true,
            "states": cases.iter().map(|(name, tiles, page)| json!({
                "name": name,
                "tiles": tiles.len(),
                "page": page + 1,
                "pages": tiles.len().div_ceil(2).max(1),
            })).collect::<Vec<_>>(),
        }))?,
    )?;
    a.renderer = Some(renderer);
    Ok(())
}}
unsafe fn tools_preview(
    a: &mut App,
    directory: &Path,
) -> std::result::Result<(), Box<dyn std::error::Error>> {
    std::fs::create_dir_all(directory)?;
    a.opacity = 1.;
    a.frame = Frame::expanded();
    a.lyric = "于是我拼命奔跑".into();
    let todo = activities::Panel {
        kind: 2,
        title: "待办清单".into(),
        value: "3 项待办".into(),
        accent: 0xfff3d79b,
        tasks: [
            ("复盘今天的工作", "2026-10-17 08:30", 0xfff3d79b),
            ("整理桌面与备份文件", "2026-10-17 09:30", 0xffb7dbcb),
            ("背单词 20 分钟", "2026-10-17 10:30 · 每天", 0xffc9bce5),
        ]
        .iter()
        .map(|(t, d, c)| activities::Task {
            title: (*t).into(),
            detail: (*d).into(),
            color: *c,
            ..Default::default()
        })
        .collect(),
        ..Default::default()
    };
    let timer = activities::Panel {
        kind: 1,
        title: "番茄钟".into(),
        value: "24:38".into(),
        subtitle: "专注 · 第 1 / 4 轮".into(),
        progress: 0.16,
        running: true,
        accent: 0xffe7a185,
        ..Default::default()
    };
    for dpi in [96., 144., 192.] {
        let scale = dpi / 96.;
        a.renderer = None;
        let mut renderer = Renderer::new(
            a.visual_hwnd,
            (a.layout.host.w * scale) as u32,
            (a.layout.host.h * scale) as u32,
            dpi as f32,
            &a.base.join("Assets/Fonts/NotoSansSC.ttf"),
        )?;
        for (name, panel) in [
            ("music", None),
            ("todos", Some(&todo)),
            ("timer", Some(&timer)),
        ] {
            let mut scene = a.scene();
            scene.panel = panel;
            scene.layout.card.h = a.card_height();
            scene.component_count = 3;
            scene.previous_panel = None;
            scene.switching = false;
            scene.notification = None;
            scene.layout_scale = scale;
            scene.lyric_age_ms = 1000.;
            scene.progress = 0.37;
            scene.secondary = "等待着夜晚的再次来临";
            scene.time_ms = 0.;
            renderer.render(&scene, false)?;
            renderer.snapshot(&directory.join(format!("{name}-{dpi:.0}.png")))?;
        }
        {
            let mut scene = a.scene();
            scene.panel = Some(&timer);
            scene.frame = Frame::hidden(a.options());
            scene.component_count = 3;
            scene.layout_scale = scale;
            scene.opacity = 1.;
            renderer.render(&scene, false)?;
            renderer.snapshot(&directory.join(format!("capsule-{dpi:.0}.png")))?;
        }
        if dpi == 144. {
            let mut spring = activities::Spring::default();
            spring.release(a.layout.card.w - 70., -650.);
            for i in 0..30 {
                let mut scene = a.scene();
                scene.panel = Some(&timer);
                scene.previous_panel = Some(&todo);
                scene.switching = true;
                scene.switch_outgoing = true;
                scene.switch_direction = 1.;
                scene.switch_offset = spring.value;
                scene.layout_scale = scale;
                scene.component_count = 3;
                renderer.render(&scene, false)?;
                renderer.snapshot(&directory.join(format!("switch-{i:02}.png")))?;
                spring.tick(1. / 60.);
            }
        }
        a.renderer = Some(renderer);
    }
    Ok(())
}
unsafe fn notification_preview(
    a: &mut App,
    directory: &Path,
) -> std::result::Result<(), Box<dyn std::error::Error>> {
    std::fs::create_dir_all(directory)?;
    a.frame = Frame::hidden(a.options());
    a.opacity = 1.;
    a.lyric = "景色は移ろい瞬く間に変わる".into();
    for dpi in [96., 120., 144., 192.] {
        a.renderer = None;
        let scale = dpi / 96.;
        let mut renderer = Renderer::new(
            a.visual_hwnd,
            (a.layout.host.w * scale) as u32,
            (a.layout.host.h * scale) as u32,
            dpi as f32,
            &a.base.join("Assets/Fonts/NotoSansSC.ttf"),
        )?;
        for amount in [0., 0.5, 1.] {
            let mut s = a.scene();
            s.notification = None;
            s.notification_mix = 0.;
            s.layout_scale = scale;
            s.lyric_age_ms = 1000.;
            s.highlight = amount;
            renderer.render(&s, false)?;
            renderer.snapshot(
                &directory.join(format!("font-{dpi:.0}-{}.png", (amount * 100.) as i32)),
            )?;
        }
        {
            let mut s = a.scene();
            s.notification = None;
            s.notification_mix = 0.;
            s.frame = Frame::expanded();
            s.layout_scale = scale;
            s.lyric_age_ms = 1000.;
            renderer.render(&s, false)?;
            renderer.snapshot(&directory.join(format!("toolbar-{dpi:.0}.png")))?;
        }
        let notice = notifications::Notice::example(&a.base);
        renderer.set_notification_icon(notice.icon.as_deref())?;
        a.banner = banner::Banner::default();
        let (base, radius) = a.shape();
        let height = renderer.notification_height(&notice, 440_f64.min(a.layout.host.w - 48.))?;
        a.banner
            .show(notice, base, radius, a.layout.host.w, height, 0., true);
        for ms in [0., 40., 80., 120., 200., 320., 640.] {
            let (r, rad, mix) = a.banner.presentation(ms / 1000.);
            let mut s = a.scene();
            s.notification_rect = r;
            s.notification_radius = rad;
            s.notification_mix = mix;
            s.layout_scale = scale;
            s.lyric_age_ms = 1000.;
            renderer.render(&s, false)?;
            renderer.snapshot(&directory.join(format!("notification-{dpi:.0}-{ms:03.0}.png")))?;
        }
        a.banner.dismiss(base, radius, 0.64, true, a.base_needed());
        for ms in [640., 680., 720., 800., 960., 1280.] {
            let (r, rad, mix) = a.banner.presentation(ms / 1000.);
            let mut s = a.scene();
            s.notification_rect = r;
            s.notification_radius = rad;
            s.notification_mix = mix;
            s.layout_scale = scale;
            s.lyric_age_ms = 1000.;
            renderer.render(&s, false)?;
            renderer.snapshot(&directory.join(format!("dismiss-{dpi:.0}-{ms:04.0}.png")))?;
        }
        for (name,body) in [("short","这是一条简短消息。"),("empty",""),("long","这是一条用于检查多行通知排版的长消息。收到新消息后，点屿会根据正文内容调整横幅高度，保留清晰的文字间距，并在显示结束后平滑返回音乐界面。")]{
            let mut notice=notifications::Notice::example(&a.base);notice.body=body.into();
            if let Some(path)=std::env::var_os("LYRICISLAND_PREVIEW_ICON"){notice.icon=std::fs::read(path).ok();notice.app_name="QQ".into();}
            renderer.set_notification_icon(notice.icon.as_deref())?;
            let height=renderer.notification_height(&notice,440.)?;
            a.banner.show(notice,base,radius,a.layout.host.w,height,0.,false);
            let (r,rad,mix)=a.banner.presentation(0.);let mut scene=a.scene();scene.notification_rect=r;scene.notification_radius=rad;scene.notification_mix=mix;scene.layout_scale=scale;
            renderer.render(&scene,false)?;renderer.snapshot(&directory.join(format!("notification-{name}-{dpi:.0}.png")))?;
            std::fs::write(directory.join(format!("height-{name}-{dpi:.0}.json")),serde_json::to_vec(&json!({"height":height,"dpi":dpi}))?)?;
        }
        a.renderer = Some(renderer);
    }
    Ok(())
}
unsafe fn icon_preview(
    a: &mut App,
    directory: &Path,
) -> std::result::Result<(), Box<dyn std::error::Error>> {
    std::fs::create_dir_all(directory)?;
    a.poll();
    a.opacity = 1.;
    a.frame = Frame::expanded();
    a.expanded = true;
    a.renderer = None;
    for dpi in [96., 120., 144., 192.] {
        let scale = dpi / 96.;
        let mut renderer = Renderer::new(
            a.visual_hwnd,
            (a.layout.host.w * scale) as u32,
            (a.layout.host.h * scale) as u32,
            dpi as f32,
            &a.base.join("Assets/Fonts/NotoSansSC.ttf"),
        )?;
        let mut scene = a.scene();
        scene.layout_scale = scale;
        scene.lyric_age_ms = 1000.;
        renderer.render(&scene, false)?;
        renderer.snapshot(&directory.join(format!("icons-{dpi:.0}.png")))?;
        std::fs::write(
            directory.join(format!("icons-{dpi:.0}.json")),
            serde_json::to_vec(&renderer.icon_bounds()?)?,
        )?;
    }
    Ok(())
}
mod consent;
/// Explicit, offline visual fixtures for the island work surfaces. These frames
/// use the production painter but do not claim live media/store integration.
fn island_work_preview(app: &mut App, directory: &Path) -> std::result::Result<(), Box<dyn std::error::Error>> {
    unsafe { island_work_preview_inner(app, directory) }
}
unsafe fn island_work_preview_inner(app: &mut App, directory: &Path) -> std::result::Result<(), Box<dyn std::error::Error>> {
    std::fs::create_dir_all(directory)?;
    app.opacity = 1.;
    app.expanded = true;
    app.frame = Frame::expanded();
    app.transition = None;
    app.music_mix = 0.;
    app.settings["IslandMaterial"] = json!("SmokedCrystal");
    app.settings["MusicExpandedLayout"] = json!("SideBySide");
    app.settings["DynamicColorHighContrast"] = json!(false);
    app.settings["Animation"] = json!(false);
    app.settings["IslandSizeMode"] = json!("Classic");
    app.layout.card.w = lyric_core::island_layout::CARD_WIDTH;
    app.layout.card.h = app.card_height();
    app.layout.card.x = (app.layout.host.w - app.layout.card.w) / 2.;
    app.layout.host.h = app.layout.host.h.max(384.);
    app.snapshot = json!({"track":{"id":"preview","title":"夜曲","artist":"周杰伦","durationSeconds":226.,"sourceApp":"Netease","sourceId":"preview"},"sourceId":"preview","isPlaying":true,"canSeek":true});
    app.lyric = "为你弹奏萧邦的夜曲".into();
    app.compact_secondary = "纪念我死去的爱情".into();
    app.selected = "music".into();
    app.components = vec!["music".into(), "todos".into()];
    let base = app.base.clone();
    app.renderer = None;
    let mut renderer = Renderer::new(app.visual_hwnd, app.layout.host.w as u32, app.layout.host.h as u32, 96., &base.join("Assets/Fonts/NotoSansSC.ttf"))?;
    renderer.set_cover(Some(&std::fs::read(base.join("Assets/DemoCover.png"))?))?;
    for name in ["music-reverted.png"] {
        let mut scene = app.scene();
        scene.title = "夜曲";
        scene.artist = "周杰伦";
        scene.lyric = "为你弹奏萧邦的夜曲";
        scene.secondary = "纪念我死去的爱情";
        scene.playing = true;
        scene.play_shape = 1.;
        scene.animate = false;
        scene.highlight = 0.42;
        scene.has_track = true;
        scene.progress = 102. / 226.;
        scene.elapsed = 102.;
        scene.duration = 226.;
        scene.audio_device = Some("AirPods Pro");
        scene.source_badge = true;
        scene.volume_level = Some(78);
        scene.lyric_age_ms = 1000.;
        scene.cover_age_ms = 1000.;
        // The card must still use the common expanded shell, with no queue
        // entry painted on it. Assert the geometry rather than trusting the fixture.
        if (app.layout.card.w - lyric_core::island_layout::CARD_WIDTH).abs() > 0.001
            || (app.layout.card.h - lyric_core::island_layout::CARD_HEIGHT).abs() > 0.001
        {
            return Err("reverted music card is not the shared expanded size".into());
        }
        renderer.render(&scene, false)?;
        renderer.snapshot(&directory.join(name))?;
    }
    app.settings["MusicExpandedLayout"] = json!("Console");
    app.music_mix = layout::MusicLayout::Console.position();
    app.layout.card.h = app.music_geometry().height;
    for (lyrics, name) in [(false, "music-console.png"), (true, "music-console-lyrics.png")] {
        app.music_console_lyrics = lyrics;
        let mut scene = app.scene();
        scene.title = "夜曲";
        scene.artist = "周杰伦 — 十一月的萧邦";
        scene.lyric = "为你弹奏萧邦的夜曲";
        scene.secondary = "纪念我死去的爱情";
        scene.previous_context = "一群嗜血的蚂蚁被腐肉所吸引";
        scene.audio_device = Some("AirPods Pro");
        scene.volume_level = Some(68);
        scene.has_track = true;
        scene.playing = true;
        scene.play_shape = 1.;
        scene.progress = 102. / 226.;
        scene.elapsed = 102.;
        scene.duration = 226.;
        scene.lyric_age_ms = 1000.;
        scene.cover_age_ms = 1000.;
        renderer.render(&scene, false)?;
        renderer.snapshot(&directory.join(name))?;
    }
    app.settings["MusicExpandedLayout"] = json!("SideBySide");
    app.music_mix = 0.;
    app.music_console_lyrics = false;
    app.music_queue_open();
    // No provider fills `items`, so this is the honest empty state. The fixture does
    // not manufacture rows: a real list is only ever painted from a provider's data.
    if app.music_queue.is_none() { return Err("offline queue fixture failed its explicit geometry gate".into()); }
    app.layout.card.w = app.card_width();
    app.layout.card.h = app.card_height();
    app.layout.card.x = (app.layout.host.w - app.layout.card.w) / 2.;
    let mut scene = app.scene();
    scene.title = "夜曲";
    scene.artist = "周杰伦";
    scene.lyric_age_ms = 1000.;
    renderer.render(&scene, false)?;
    renderer.snapshot(&directory.join("music-queue-layer-v2.png"))?;
    app.music_queue_back();
    let now = todos::Now { date: "2026-12-03".into(), time: "23:00".into() };
    let future = todos::add_minutes(&now.date, &now.time, 60);
    let before = todos::Todo { id: "preview-todo".into(), title: "整理本周设计复盘纪要".into(), content: "归档评审结论".into(), date: future[..10].into(), time: future[11..].into(), daily: false, color: "#F3D79B".into(), completed: false, completed_date: None, last_reminded_date: Some(now.date.clone()), snooze_until: None };
    let mut expected = before.clone();
    expected.completed = true;
    expected.completed_date = Some(now.date.clone());
    let other = todos::Todo { id: "preview-other".into(), title: "准备明日评审材料".into(), content: String::new(), date: future[..10].into(), time: future[11..].into(), daily: false, color: "#55BAFF".into(), completed: false, completed_date: None, last_reminded_date: None, snooze_until: None };
    app.todos.items = vec![expected.clone(), other];
    app.todo_now = now;
    app.todo_work.mutation = Some(island_work::TodoMutation { id: before.id.clone(), before: before.clone(), expected, original_index: 0, action: island_work::TodoAction::Complete, undo: Some(Instant::now() + island_work::UNDO_LIFETIME), error: None });
    app.todo_work.feedback = Some((format!("已勾掉「{}」", before.title), Instant::now() + island_work::UNDO_LIFETIME));
    app.refresh_components();
    // The fixture must paint the todo surface, not fall back to the music card.
    app.selected = "todos".into();
    app.panel = app.component_panel("todos");
    if app.panel.as_ref().map(|p| p.kind) != Some(2) || app.selected != "todos" {
        return Err("offline todo fixture did not select the todo panel".into());
    }
    app.layout.card.w = app.card_width();
    app.layout.card.h = app.card_height();
    if (app.layout.card.w - lyric_core::island_layout::CARD_WIDTH).abs() > 0.001 || (app.layout.card.h - lyric_core::island_layout::CARD_HEIGHT).abs() > 0.001 {
        return Err("offline todo fixture did not get the A1 tool-card size".into());
    }
    app.layout.card.x = (app.layout.host.w - app.layout.card.w) / 2.;
    let scene = app.scene();
    if scene.panel.as_ref().map(|p| p.kind) != Some(2) {
        return Err("offline todo fixture scene lost its panel".into());
    }
    renderer.render(&scene, false)?;
    renderer.snapshot(&directory.join("todo-undo.png"))?;
    std::fs::write(directory.join("report.json"), serde_json::to_vec_pretty(&json!({"success":true,"mode":"offline-production-renderer","dpi":96,"files":["music-console.png","music-console-lyrics.png","music-reverted.png","music-queue-layer-v2.png","todo-undo.png"],"liveMediaProbe":false,"liveTodoMutation":false,"queueItems":0}))?)?;
    app.renderer = Some(renderer);
    Ok(())
}
/// Render one deterministic A1 transition frame through the production
/// renderer and record both the paint-only dock and the still-gated input dock.
fn a1_shot<'a>(
    app: &'a App,
    renderer: &mut Renderer,
    directory: &Path,
    name: &str,
    phase: &str,
    sample_ms: f64,
    dpi: f64,
    title: &'a str,
    artist: &'a str,
    device: Option<&'a str>,
    manifest: &mut Vec<serde_json::Value>,
) -> std::result::Result<(), Box<dyn std::error::Error>> {
    let mut scene = app.scene();
    scene.music_layout = layout::MusicLayout::SideBySide;
    scene.music_mix = 0.;
    scene.layout_scale = dpi / 96.;
    scene.title = title;
    scene.artist = artist;
    scene.lyric = "为你弹奏萧邦的夜曲";
    scene.previous_context = "一群嗜血的蚂蚁被腐肉所吸引";
    scene.secondary = "纪念我死去的爱情";
    scene.next_context = "";
    scene.playing = true;
    scene.play_shape = 1.;
    scene.animate = false;
    scene.highlight = 0.42;
    scene.has_track = true;
    scene.progress = 102. / 226.;
    scene.elapsed = 102.;
    scene.duration = 226.;
    scene.audio_device = device;
    scene.source_badge = true;
    scene.volume_level = Some(78);
    scene.volume_muted = false;
    scene.lyric_age_ms = 1000.;
    scene.cover_age_ms = 1000.;
    scene.component_count = 1;
    unsafe {
        renderer.render(&scene, false)?;
        renderer.snapshot(&directory.join(name))?;
    }
    let (expanded_w, compact_w) = crate::motion::transition_content_weights(app.frame);
    let mut hit_probe = serde_json::Map::new();
    let centre = |r: Rect| (app.layout.card.x + r.x + r.w / 2., app.layout.card.y + r.y + r.h / 2.);
    if app.selected == "music" {
        let g = app.music_geometry();
        let (x, y) = centre(g.progress_hit);
        hit_probe.insert("progress".into(), json!(app.hit(x, y)));
        let (x, y) = centre(g.volume_hit);
        hit_probe.insert("volume".into(), json!(app.hit(x, y)));
        let (x, y) = centre(g.cover);
        hit_probe.insert("cover".into(), json!(app.hit(x, y)));
    } else if app.selected == "todos" {
        let footer = layout::todo_footer(app.layout.card.w, app.layout.card.h);
        let (x, y) = centre(footer);
        hit_probe.insert("todo_footer".into(), json!(app.hit(x, y)));
        let close = layout::activity_close(app.layout.card.w);
        let (x, y) = centre(close);
        hit_probe.insert("close".into(), json!(app.hit(x, y)));
    }
    manifest.push(json!({
        "file": name,
        "phase": phase,
        "dpi": dpi,
        "sample_ms": sample_ms,
        "slide_offset": app.slide.value,
        "card_reveal": app.frame.card_reveal,
        "card_opacity": app.frame.card_opacity,
        "content_opacity": app.frame.content_opacity,
        "content_weights": [expanded_w, compact_w],
        "card_actions_ready": app.card_actions_ready(),
        "hit_probe": hit_probe,
        "title": title,
        "artist": artist,
        "device": device,
    }));
    Ok(())
}

fn run() -> std::result::Result<(), Box<dyn std::error::Error>> {
    unsafe {
        let args = std::env::args().collect::<Vec<_>>();
        if let Some(i) = args.iter().position(|s| s == "--test-pipe") {
            if let Some(pipe) = args.get(i + 1) {
                std::env::set_var("LYRICISLAND_TEST_PIPE", pipe);
            }
        }

        if let Some(i) = args.iter().position(|s| s == "--restart-after") {
            let pid = args
                .get(i + 1)
                .and_then(|s| s.parse::<u32>().ok())
                .ok_or("invalid restart PID")?;
            if let Ok(parent) = OpenProcess(PROCESS_ACCESS_RIGHTS(0x00100000), false, pid) {
                let result = WaitForSingleObject(parent, 15000);
                let _ = CloseHandle(parent);
                if result != WAIT_OBJECT_0 {
                    return Err("等待旧实例退出超时".into());
                }
            }
        }
        if args.get(1).is_some_and(|s| s == "--check-update") {
            let report = lyric_backend::updates::check_channel(args.get(3).map(String::as_str).unwrap_or("stable"))
                .unwrap_or_else(|e| json!({"success":false,"message":e}));
            std::fs::write(
                args.get(2).ok_or("missing report")?,
                serde_json::to_vec_pretty(&report)?,
            )?;
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--app-icon") {
            let id = args.get(2).ok_or("missing app id")?;
            let path = args.get(3).ok_or("missing output path")?;
            let args_pixels = args.get(4).and_then(|value| value.parse::<u32>().ok()).unwrap_or(64);
            std::thread::spawn({
                let id = id.clone();
                let path = path.clone();
                move || -> std::result::Result<(), String> {
                    use windows::Win32::System::Com::{CoInitializeEx, CoUninitialize, COINIT_APARTMENTTHREADED};
                    CoInitializeEx(None, COINIT_APARTMENTTHREADED).ok().map_err(|e| e.to_string())?;
                    let icon = app_icon::shell_icon(&id, args_pixels);
                    CoUninitialize();
                    let bytes = icon.ok_or("Windows application icon unavailable")?;
                    std::fs::write(path, bytes).map_err(|e| e.to_string())
                }
            })
            .join()
            .map_err(|_| "icon worker failed")??;
            return Ok(());
        }

        if args.get(1).is_some_and(|s| s == "--activation-check") {
            let title = w!("LyricIsland activation test");
            let h = CreateWindowExW(
                WINDOW_EX_STYLE(0),
                w!("STATIC"),
                title,
                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                0,
                0,
                200,
                100,
                None,
                None,
                None,
                None,
            )?;
            let _ = ShowWindow(h, SW_MINIMIZE);
            let result = activation::open(&std::env::current_exe()?.to_string_lossy());
            let success = result.is_ok() && !IsIconic(h).as_bool() && GetForegroundWindow() == h;
            std::fs::write(
                args.get(2).ok_or("missing report")?,
                serde_json::to_vec_pretty(
                    &json!({"success":success,"restoredMinimizedWindow":!IsIconic(h).as_bool(),"error":result.err()}),
                )?,
            )?;
            let _ = DestroyWindow(h);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--notification-info") {
            let report = std::thread::spawn(|| {
                let _ = windows::Win32::System::WinRT::RoInitialize(
                    windows::Win32::System::WinRT::RO_INIT_MULTITHREADED,
                );
                notifications::diagnostics()
            })
            .join()
            .map_err(|_| "notification diagnostic failed")?;
            std::fs::write(
                args.get(2).ok_or("missing report path")?,
                serde_json::to_vec_pretty(&report)?,
            )?;
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--motion-trace") {
            return traces(Path::new(args.get(2).ok_or("missing directory")?));
        }
        if args.get(1).is_some_and(|s| s == "--media-info") {
            let data = std::thread::spawn(|| {
                lyric_backend::media::control_diagnostics().map_err(|e| e.to_string())
            })
            .join()
            .map_err(|_| "media diagnostics worker failed")??;
            std::fs::write(
                args.get(2).ok_or("missing output path")?,
                serde_json::to_vec_pretty(&data)?,
            )?;
            return Ok(());
        }
        let icon_mode = args.get(1).is_some_and(|s| s == "--icon-preview");
        let font_mode = args.get(1).is_some_and(|s| s == "--font-check");
        let notice_mode = args.get(1).is_some_and(|s| s == "--notification-preview");
        let cover_mode = args.get(1).is_some_and(|s| s == "--cover-preview");
        let tool_mode = args.get(1).is_some_and(|s| s == "--tools-preview");
        let preview_mode = args.get(1).is_some_and(|s| {
            s == "--glow-preview"
                || s == "--liquid-preview"
                || s == "--resident-preview"
                || s == "--startup-ui-preview"
                || s == "--motion-capture"
                || s == "--performance-check"
                || s == "--immersive-preview"
                || s == "--m3e-preview"
                || s == "--cover-radius-preview"
                || s == "--material-surfaces-preview"
                || s == "--island-materials-preview"
                || s == "--expanded-material-preview"
                || s == "--drag-preview"
                || s == "--expanded-cards-preview"
                || s == "--lightfield-preview"
                || s == "--acrylic-cover-preview"
                || s == "--upgrade-preview"
                || s == "--a3-review03-preview"
                || s == "--mini-preview"
                || s == "--a1-preview"
                || s == "--a1-states-preview"
                || s == "--a1-transition-preview"
                || s == "--integration-preview"
                || s == "--agent-preview"
                || s == "--agent-card-preview"
                || s == "--wellness-preview"
                || s == "--top-popup-preview"
                || s == "--popup-center-preview"
                || s == "--island-work-preview"
                || s == "--lyric-marquee-preview"
                || s == "--square-corners-preview"
        }) || tool_mode
            || cover_mode
            || icon_mode
            || font_mode
            || notice_mode
            || args.get(1).is_some_and(|s| s == "--animation-preview");
        let demo = preview_mode || args.iter().any(|s| s == "--demo");
        // One island per desktop, so a second copy must not start. It used to exit without a word,
        // which made a freshly built portable copy look broken: double-clicking it did nothing at all
        // while the installed version answered every click. The mutex is taken before any window is
        // created so the refused copy never flashes an island on its way out.
        let test_pipe = std::env::var("LYRICISLAND_TEST_PIPE").unwrap_or_default();
        let mutex_name = if test_pipe.starts_with("LyricIsland.Settings.test.") {
            format!("Local.LyricIsland.Native.Test.{test_pipe}")
        } else {
            "Local.LyricIsland.Native.Vello.v3".into()
        };
        let mutex_name = mutex_name.encode_utf16().chain(Some(0)).collect::<Vec<_>>();
        let mutex = CreateMutexW(None, true, PCWSTR(mutex_name.as_ptr()))?;
        if GetLastError() == ERROR_ALREADY_EXISTS {
            let _ = CloseHandle(mutex);
            // Not while logging in: a dialog nobody asked for, before the desktop has settled, is
            // worse than staying quiet.
            if !preview_mode && !args.iter().any(|s| s == "--startup") {
                let current = io::pipe_request(
                    &std::env::var("LYRICISLAND_TEST_PIPE")
                        .unwrap_or_else(|_| "LyricIsland.Native.Settings.v1".into()),
                    &json!({"version":1,"command":"state"}),
                )
                .unwrap_or_default();
                let message=format!("已有点屿 {} 正在运行。\r\n你正在启动的是此目录的 {}，不会跳转或改用安装版。\r\n\r\n请先从托盘退出正在运行的点屿，再启动这一份。",current["version"].as_str().unwrap_or("（版本未知）"),DISPLAY_VERSION);
                let text = message.encode_utf16().chain(Some(0)).collect::<Vec<_>>();
                let title = format!("点屿 · DotIsle {}", DISPLAY_VERSION)
                    .encode_utf16()
                    .chain(Some(0))
                    .collect::<Vec<_>>();
                MessageBoxW(
                    None,
                    PCWSTR(text.as_ptr()),
                    PCWSTR(title.as_ptr()),
                    MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND,
                );
            }
            return Ok(());
        }
        // A previous island run may have left its center holding the single-instance
        // mutex and the wake event. Clear those leftovers before spawning our own.
        if !preview_mode {
            reap_foreign_centers();
        }
        let base = font_base();
        let data = if let Some(i) = args.iter().position(|s| s == "--data-dir") {
            PathBuf::from(args.get(i + 1).ok_or("missing data directory")?)
        } else if !base.join("Portable.json").is_file() && base.join("Installed.json").exists() {
            let marker = io::read_settings(&base.join("Installed.json"));
            marker["dataDirectory"]
                .as_str()
                .map(PathBuf::from)
                .unwrap_or_else(|| io::data_directory())
        } else {
            base.join("Data")
        };
        if !demo && !consent::ensure(&data)? {return Ok(())}
        if !demo
            && std::env::var_os("LYRICISLAND_TEST_PIPE").is_none()
            && !base.join("Portable.json").is_file()
            && base.join("Installed.json").is_file()
            && base.join("Uninstall.exe").is_file()
        {
            let _ = std::process::Command::new(base.join("Uninstall.exe"))
                .creation_flags(0x08000000)
                .arg("--repair-if-needed")
                .arg(&base)
                .spawn();
        }
        let owner = Box::new(RefCell::new(App::new(base, data, demo)));
        let owner_ptr = &*owner as *const RefCell<App>;
        let mut app = owner.borrow_mut();
        create(&mut app, owner_ptr, preview_mode)?;
        if args.get(1).is_some_and(|s| s == "--glow-preview") {
            glow_preview::run(
                &mut app,
                Path::new(args.get(2).ok_or("missing glow preview directory")?),
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--liquid-preview") {
            liquid_preview::run(
                &mut app,
                Path::new(args.get(2).ok_or("missing liquid preview directory")?),
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--wellness-preview") {
            wellness_preview(&mut app, Path::new(args.get(2).ok_or("missing wellness capture directory")?))?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--top-popup-preview") {
            top_popup_preview(&mut app, Path::new(args.get(2).ok_or("missing top popup capture directory")?))?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--popup-center-preview") {
            popup_center_preview(&mut app, Path::new(args.get(2).ok_or("missing popup center capture directory")?))?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--agent-preview") {
            agent_preview(&mut app,Path::new(args.get(2).ok_or("missing agent capture directory")?))?;
            let _=DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--agent-card-preview") {
            agent_card_preview(&mut app, Path::new(args.get(2).ok_or("missing agent card capture directory")?))?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--startup-ui-preview") {
            startup_preview::run(
                &mut app,
                Path::new(args.get(2).ok_or("missing startup capture directory")?),
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--immersive-preview") {
            immersive_preview::run(
                &mut app,
                Path::new(args.get(2).ok_or("missing immersive directory")?),
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--lyric-marquee-preview") {
            lyric_marquee_preview::run(
                &mut app,
                Path::new(args.get(2).ok_or("missing lyric marquee preview directory")?),
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--square-corners-preview") {
            square_corners_preview::run(
                &mut app,
                Path::new(args.get(2).ok_or("missing square corners preview directory")?),
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--motion-capture") {
            motion_preview::run(
                &mut app,
                Path::new(args.get(2).ok_or("missing motion directory")?),
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--performance-check") {
            m3e_preview::benchmark(
                &mut app,
                Path::new(args.get(2).ok_or("missing performance directory")?),
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--cover-radius-preview") {
            material_preview::cover_radii(
                &mut app,
                Path::new(args.get(2).ok_or("missing radius preview directory")?),
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--lightfield-preview") {
            material_preview::lightfield(
                &mut app,
                Path::new(args.get(2).ok_or("missing lightfield preview directory")?),
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--acrylic-cover-preview") {
            material_preview::acrylic_cover(
                &mut app,
                Path::new(args.get(2).ok_or("missing acrylic cover preview directory")?),
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--upgrade-preview") {
            material_preview::upgrade(
                &mut app,
                Path::new(args.get(2).ok_or("missing upgrade preview directory")?),
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--a3-review03-preview") {
            material_preview::a3_review03(
                &mut app,
                Path::new(args.get(2).ok_or("missing A3 review03 preview directory")?),
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args
            .get(1)
            .is_some_and(|s| s == "--material-surfaces-preview")
        {
            material_preview::surfaces(
                &mut app,
                Path::new(args.get(2).ok_or("missing preview directory")?),
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--island-materials-preview") {
            material_preview::island_materials(
                &mut app,
                Path::new(args.get(2).ok_or("missing island materials preview directory")?),
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--expanded-material-preview") {
            let dir = Path::new(args.get(2).ok_or("missing preview directory")?);
            std::fs::create_dir_all(dir)?;
            app.opacity = 1.;
            app.frame = Frame::expanded();
            app.lyric = "晚风轻轻，音乐刚好".into();
            let mut r = app.renderer.take().unwrap();
            r.set_cover(Some(&std::fs::read(app.base.join("Assets/DemoCover.png"))?))?;
            // Mini and Classic share one expanded card geometry: the legacy
            // MiniExpandedMaterial key is compatibility-only and must not invent a
            // shorter card. Use the real A1 card width and the runtime height so the
            // capture cannot hide a layout that production never paints.
            app.music_mix = 0.;
            app.layout.card.w = lyric_core::island_layout::CARD_WIDTH;
            app.layout.card.x = (app.layout.host.w - app.layout.card.w) / 2.;
            app.layout.card.h = app.card_height();
            for mini in [false, true] {
                app.settings["IslandSizeMode"] = json!(if mini { "Mini" } else { "Classic" });
                for material in ["SmokedCrystal", "LightField", "AcrylicClassic"] {
                    for tool in [false, true] {
                        app.settings["IslandMaterial"] = json!(material);
                        app.settings["MiniExpandedMaterial"] = json!(material);
                        let mut store = timers::Store::new(PathBuf::new());
                        let id = store
                            .create(&json!({"mode":"countdown","duration":300}))
                            .unwrap();
                        let panel = store.items.iter().find(|t| t.id == id).unwrap().panel();
                        let mut scene = app.scene();
                        scene.panel = if tool { Some(&panel) } else { None };
                        scene.title = "晚风电台";
                        scene.artist = "DotIsle";
                        scene.elapsed = 83.;
                        scene.duration = 236.;
                        scene.progress = 0.35;
                        scene.lyric_age_ms = 1000.;
                        r.render(&scene, false)?;
                        r.snapshot(&dir.join(format!(
                            "{}-{}-{}.png",
                            if mini { "mini" } else { "classic" },
                            material,
                            if tool { "timer" } else { "music" }
                        )))?;
                    }
                }
            }
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--expanded-cards-preview") {
            // 离线证据：所有灵动岛展开卡类型统一为 404 × 168 外壳，逐类输出 PNG。
            let dir = Path::new(args.get(2).ok_or("missing expanded cards preview directory")?);
            std::fs::create_dir_all(dir)?;
            app.opacity = 1.;
            app.expanded = true;
            app.held = true;
            app.frame = Frame::expanded();
            app.transition = None;
            app.settings["IslandSizeMode"] = json!("Classic");
            app.settings["IslandMaterial"] = json!("LightField");
            app.settings["MusicExpandedLayout"] = json!("SideBySide");
            app.settings["DynamicColorHighContrast"] = json!(false);
            app.lyric = "晚风轻轻，音乐刚好".into();
            app.demo = true;
            app.snapshot["track"] = json!({
                "title": "光屿漫步", "artist": "DotIsle · 晚风电台",
                "durationSeconds": 236., "sourceApp": "cloudmusic.exe",
                "sourceId": "cloudmusic.exe", "id": "expanded-cards-preview"
            });
            app.snapshot["isPlaying"] = json!(true);
            app.snapshot["canSeek"] = json!(true);
            app.snapshot["sourceId"] = json!("cloudmusic.exe");
            let w = app.card_width();
            let h = lyric_core::island_layout::CARD_HEIGHT;
            app.layout.card.w = w;
            app.layout.card.h = h;
            app.layout.card.x = (app.layout.host.w - w) / 2.;
            app.layout.host.h = app.layout.host.h.max(
                app.layout.card.y + app.layout.card.h + lyric_core::island_layout::DRAG_BOTTOM_MARGIN,
            );
            let timer_panel = |title: &str, value: &str, subtitle: &str, progress: f64,
                               running: bool, indefinite: bool, primary: &str| {
                activities::Panel {
                    kind: 1,
                    title: title.into(),
                    value: value.into(),
                    subtitle: subtitle.into(),
                    progress,
                    running,
                    accent: 0xff6fa8dc,
                    timer: Some(activities::TimerPresentation {
                        label: title.into(),
                        elapsed: value.into(),
                        footnote: subtitle.into(),
                        primary: primary.into(),
                        expanded_value: value.into(),
                        indefinite,
                        elapsed_ms: 543_000,
                    }),
                    ..Default::default()
                }
            };
            let cases: Vec<(&str, &str, Option<activities::Panel>)> = vec![
                ("timer-countdown", "timer:preview-count",
                    Some(timer_panel("计时", "14:57", "倒计时", 0.62, true, false, "暂停"))),
                ("timer-stopwatch", "timer:preview-watch",
                    Some(timer_panel("秒表", "00:05", "秒表", 0., true, true, "停止"))),
                ("timer-focus", "timer:preview-focus",
                    Some(timer_panel("专注", "25:00", "阅读", 0.4, true, false, "暂停"))),
                ("music", "music", None),
                ("todos", "todos", Some(activities::Panel {
                    kind: 2,
                    title: "待办提醒".into(),
                    value: "2 项".into(),
                    subtitle: "今天".into(),
                    completed: 0,
                    total_items: 2,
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
                    ..Default::default()
                })),
                ("update", "update", Some(activities::Panel {
                    kind: 3,
                    title: "正在更新 点屿 5.5.6".into(),
                    value: "42%".into(),
                    subtitle: "正在下载".into(),
                    progress: 0.42,
                    running: true,
                    tasks: vec![activities::Task {
                        title: "取消下载".into(),
                        ..Default::default()
                    }],
                    ..Default::default()
                })),
                ("plugin", "plugin:preview", Some(activities::Panel {
                    kind: 4,
                    title: "天气".into(),
                    value: "24°".into(),
                    subtitle: "多云".into(),
                    blocks: vec![dotisle_domain::plugins::ResolvedBlock {
                        kind: "metric".into(),
                        text: "24°".into(),
                        ..Default::default()
                    }],
                    ..Default::default()
                })),
                ("resident", resident::ID, Some(activities::Panel {
                    kind: resident::KIND,
                    ..Default::default()
                })),
                ("agent", agent_island::ID, Some(activities::Panel {
                    kind: agent_island::KIND,
                    ..Default::default()
                })),
            ];
            let scale = 1.5_f64;
            let mut r = app.renderer.take().ok_or("renderer unavailable")?;
            r.resize(
                (app.layout.host.w * scale).ceil() as u32,
                (app.layout.host.h * scale).ceil() as u32,
                (96. * scale) as f32,
            );
            r.set_cover(Some(&std::fs::read(app.base.join("Assets/DemoCover.png"))?))?;
            for (name, selected, panel) in cases {
                app.selected = selected.into();
                app.panel = panel;
                if name == "agent" {
                    // 展开卡预览注入虚构额度瓦片：没有注入时 AI 额度卡只剩标题与关闭键。
                    app.agent = Some(Box::default());
                    app.agent_view_mut().tiles = demo_quota_tiles().into_iter().take(3).collect();
                }
                let mut scene = app.scene();
                scene.layout_scale = scale;
                scene.opacity = 1.;
                scene.animate = false;
                scene.time_ms = 900.;
                r.render(&scene, false)?;
                r.snapshot(&dir.join(format!("{name}.png")))?;
            }
            // 多卡切换中帧：音乐卡向左滑出，计时卡从右侧进入（原版单卡横向切换）。
            app.selected = "music".into();
            app.panel = None;
            let switch_timer =
                timer_panel("计时", "14:57", "倒计时", 0.62, true, false, "暂停");
            let mut scene = app.scene();
            scene.layout_scale = scale;
            scene.opacity = 1.;
            scene.animate = false;
            scene.time_ms = 900.;
            scene.drag_active = true;
            scene.drag_panel = Some(&switch_timer);
            scene.swipe_offset = -140.;
            r.render(&scene, false)?;
            r.snapshot(&dir.join("switch-1-mid.png"))?;
            std::fs::write(
                dir.join("expanded-cards.json"),
                serde_json::to_vec_pretty(&json!({
                    "card": app.layout.card,
                    "host": app.layout.host,
                    "height": h,
                }))?,
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--drag-preview") {
            // Offline evidence for the elastic drag: render the same expanded music
            // card at rest (1.0), mid-drag stretch (1.085 / 0.965) and press (0.985).
            let dir = Path::new(args.get(2).ok_or("missing preview directory")?);
            std::fs::create_dir_all(dir)?;
            app.opacity = 1.;
            app.frame = Frame::expanded();
            app.lyric = "晚风轻轻，音乐刚好".into();
            app.music_mix = 0.;
            app.layout.card.w = lyric_core::island_layout::CARD_WIDTH;
            app.layout.card.x = (app.layout.host.w - app.layout.card.w) / 2.;
            app.layout.card.h = app.card_height();
            app.settings["IslandSizeMode"] = json!("Classic");
            app.settings["IslandMaterial"] = json!("LightField");
            app.snapshot["sourceId"] = json!("cloudmusic.exe");
            app.snapshot["track"] = json!({
                "title": "光屿漫步", "artist": "DotIsle · 晚风电台",
                "durationSeconds": 236., "sourceApp": "cloudmusic.exe",
                "sourceId": "cloudmusic.exe", "id": "drag-preview"
            });
            let deadline = Instant::now() + Duration::from_secs(3);
            while Instant::now() < deadline {
                match app.notification_icons.get("cloudmusic.exe", 64) {
                    crate::app_icon::Lookup::Ready(icon) => {
                        app.music_source_icon = Some(icon.image);
                        break;
                    }
                    crate::app_icon::Lookup::Missing(_) => break,
                    crate::app_icon::Lookup::Pending => {
                        std::thread::sleep(Duration::from_millis(10));
                    }
                }
            }
            let mut r = app.renderer.take().ok_or("renderer unavailable")?;
            r.set_cover(Some(&std::fs::read(app.base.join("Assets/DemoCover.png"))?))?;
            for (name, sx, sy) in [
                ("rest", 1.0, 1.0),
                ("stretch", 1.085, 0.965),
                ("press", 0.985, 0.985),
            ] {
                let mut scene = app.scene();
                scene.drag_scale_x = sx;
                scene.drag_scale_y = sy;
                scene.title = "光屿漫步";
                scene.artist = "DotIsle · 晚风电台";
                scene.lyric = "晚风轻轻，音乐刚好";
                scene.has_lyric = true;
                scene.secondary = "星光落在海面上";
                scene.playing = true;
                scene.source_badge = true;
                scene.music_source = "cloudmusic.exe";
                scene.elapsed = 83.;
                scene.duration = 236.;
                scene.progress = 0.35;
                scene.lyric_age_ms = 1000.;
                r.render(&scene, false)?;
                r.snapshot(&dir.join(format!("drag-{name}.png")))?;
            }
            // 原地液体拖拽证据：dx=±240 的画面拉伸对比。窗口矩形恒定不变，
            // 卡片中心只在画面内平移 elastic_drag 给出的 ox，JSON 的 window_delta 恒为 0。
            let mut samples = Vec::new();
            for (name, dx, dy) in [
                ("drag-right", 240., 0.),
                ("drag-left", -240., 0.),
                ("drag-down", 0., 180.),
            ] {
                let (ox, oy, sx, sy) = lyric_core::shared_motion::elastic_drag(dx, dy);
                let mut scene = app.scene();
                scene.drag_scale_x = sx;
                scene.drag_scale_y = sy;
                // 窗口不动：画面偏移就是 elastic_drag 的 ox/oy 本身。
                scene.drag_render_x = ox;
                scene.drag_render_y = oy;
                scene.title = "光屿漫步";
                scene.artist = "DotIsle · 晚风电台";
                scene.lyric = "晚风轻轻，音乐刚好";
                scene.has_lyric = true;
                scene.secondary = "星光落在海面上";
                scene.playing = true;
                scene.source_badge = true;
                scene.music_source = "cloudmusic.exe";
                scene.elapsed = 83.;
                scene.duration = 236.;
                scene.progress = 0.35;
                scene.lyric_age_ms = 1000.;
                r.render(&scene, false)?;
                r.snapshot(&dir.join(format!("{name}.png")))?;
                samples.push(json!({
                    "name": name,
                    "cursor": { "dx": dx, "dy": dy },
                    "card_center_shift": { "x": ox, "y": oy },
                    "scale_visual": { "sx": sx, "sy": sy },
                    // 窗口从不 SetWindowPos / 不 remember_position。
                    "window_delta": { "x": 0, "y": 0 },
                }));
            }
            std::fs::write(
                dir.join("drag-window.json"),
                serde_json::to_vec_pretty(&json!({
                    "mode": "in-place-liquid",
                    "samples": samples,
                }))?,
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--mini-preview") {
            let dir = Path::new(args.get(2).ok_or("missing preview directory")?);
            std::fs::create_dir_all(dir)?;
            app.opacity = 1.;
            app.lyric = "晚风轻轻，音乐刚好".into();
            app.settings["IslandSizeMode"] = json!("Mini");
            app.settings["SettingsTheme"] = json!("Light");
            app.renderer = None;
            for scale in [1., 1.5, 2.] {
                let mut r = Renderer::new(
                    app.visual_hwnd,
                    (app.layout.host.w * scale) as u32,
                    (app.layout.host.h * scale) as u32,
                    (96. * scale) as f32,
                    &app.base.join("Assets/Fonts/NotoSansSC.ttf"),
                )?;
                r.set_cover(Some(&std::fs::read(app.base.join("Assets/DemoCover.png"))?))?;
                app.layout.set_compact(276., 14.);
                app.layout.card.w = 400.;
                app.layout.card.x = (app.layout.host.w - app.layout.card.w) / 2.;
                app.layout.card.h = app.card_height();
                app.frame = Frame::hidden(app.options());
                let mut s = app.scene();
                s.layout_scale = scale;
                s.time_ms = 900.;
                s.lyric_age_ms = 1000.;
                r.render(&s, false)?;
                r.snapshot(&dir.join(format!("mini-capsule-{scale}.png")))?;
                app.frame = Frame::expanded();
                let mut s = app.scene();
                s.layout_scale = scale;
                s.title = "晚风电台";
                s.artist = "DotIsle";
                s.elapsed = 83.;
                s.duration = 236.;
                s.progress = 0.35;
                s.component_count = 3;
                r.render(&s, false)?;
                r.snapshot(&dir.join(format!("mini-music-{scale}.png")))?;
                let mut store = timers::Store::new(PathBuf::new());
                for (name, v) in [
                    ("timer", json!({"mode":"countdown","duration":300})),
                    ("stopwatch", json!({"mode":"stopwatch"})),
                    ("pomodoro", json!({"mode":"pomodoro","focus":1500})),
                    (
                        "workflow",
                        json!({"mode":"workflow","stages":[{"name":"专注","seconds":1500},{"name":"休息","seconds":300}]}),
                    ),
                ] {
                    let id = store.create(&v).unwrap();
                    let p = store.items.iter().find(|t| t.id == id).unwrap().panel();
                    app.layout.card.h = app.card_height();
                    let mut s = app.scene();
                    s.panel = Some(&p);
                    s.layout_scale = scale;
                    s.component_count = 3;
                    r.render(&s, false)?;
                    r.snapshot(&dir.join(format!("mini-{name}-{scale}.png")))?;
                }
                let p = activities::Panel {
                    kind: 2,
                    title: "今天的待办".into(),
                    tasks: vec![
                        activities::Task {
                            id: "a".into(),
                            title: "整理今天的想法".into(),
                            color: 0xff6ea8ff,
                            ..Default::default()
                        },
                        activities::Task {
                            id: "b".into(),
                            title: "让工作告一段落".into(),
                            color: 0xff9b8bd7,
                            ..Default::default()
                        },
                    ],
                    ..Default::default()
                };
                let mut s = app.scene();
                s.panel = Some(&p);
                s.component_count = 3;
                r.render(&s, false)?;
                r.snapshot(&dir.join(format!("mini-todos-{scale}.png")))?;
                app.layout.card.h = app.card_height();
                app.updates.state = json!({"phase":"downloading","version":"演示","percent":43,"receivedBytes":4300000,"totalBytes":10000000});
                let p = app.updates.panel();
                let mut s = app.scene();
                s.panel = Some(&p);
                s.component_count = 3;
                r.render(&s, false)?;
                r.snapshot(&dir.join(format!("mini-update-{scale}.png")))?;
            }
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if cover_mode {
            // Capture the actual text layers with both surface tint switches disabled.
            let dir = Path::new(args.get(2).ok_or("missing directory")?);
            std::fs::create_dir_all(dir)?;
            app.opacity = 1.;
            app.lyric = "晚风轻轻，音乐刚好".into();
            let mut r = app.renderer.take().unwrap();
            for cover in ["red", "blue", "missing"] {
                let bytes = if cover == "missing" {
                    None
                } else {
                    Some(std::fs::read(dir.join(format!("{cover}.png")))?)
                };
                r.set_cover(bytes.as_deref())?;
                for mini in [false, true] {
                    for expanded in [false, true] {
                        for enabled in [false, true] {
                            let mut scene = app.scene();
                            scene.mini = mini;
                            scene.frame = if expanded {
                                Frame::expanded()
                            } else {
                                Frame::hidden(app.options())
                            };
                            scene.material = renderer::Material::SmokedCrystal;
                            scene.classic_capsule = renderer::Material::SmokedCrystal;
                            scene.mini_capsule = renderer::Material::SmokedCrystal;
                            scene.cover_background = false;
                            scene.expanded_cover_background = false;
                            scene.cover_overlay = false;
                            scene.lyric_cover_color = enabled;
                            scene.layout.set_compact(276., if mini { 14. } else { 40. });
                            if mini {
                                scene.layout.card.h = scene.layout.card.h * 0.5 + 10.;
                            }
                            scene.highlight = 0.65;
                            scene.progress_color = 0xffa9e6cd;
                            scene.lyric_age_ms = 1000.;
                            scene.cover_age_ms = 1000.;
                            scene.animate = false;
                            scene.time_ms = 0.;
                            r.render(&scene, false)?;
                            r.snapshot(
                                &dir.join(format!("lyric-{cover}-{mini}-{expanded}-{enabled}.png")),
                            )?;
                        }
                    }
                }
            }
            app.renderer = Some(r);
            let dir = Path::new(args.get(2).ok_or("missing directory")?);
            std::fs::create_dir_all(dir)?;
            app.poll();
            app.opacity = 1.;
            app.frame = Frame::expanded();
            let mut r = app.renderer.take().unwrap();
            for name in ["red", "blue", "white"] {
                r.set_cover(Some(&std::fs::read(dir.join(format!("{name}.png")))?))?;
                for enabled in [false, true] {
                    for (label, material) in [
                        ("classic", renderer::Material::SmokedCrystal),
                        ("acrylic", renderer::Material::SmokedCrystal),
                    ] {
                        let mut scene = app.scene();
                        scene.material = material;
                        scene.cover_background = enabled;
                        scene.expanded_cover_background = enabled;
                        scene.lyric_age_ms = 1000.;
                        scene.cover_age_ms = 1000.;
                        r.render(&scene, false)?;
                        let file = format!("{label}-{name}-{enabled}.png");
                        r.snapshot(&dir.join(file))?;
                    }
                }
            }
            r.set_cover(Some(&std::fs::read(dir.join("artwork.png"))?))?;
            for mini in [false, true] {
                for expanded in [false, true] {
                    for island in [false, true] {
                        for card in [false, true] {
                            for overlay in [false, true] {
                                let mut scene = app.scene();
                                scene.mini = mini;
                                scene.frame = if expanded {
                                    Frame::expanded()
                                } else {
                                    Frame::hidden(app.options())
                                };
                                scene.classic_capsule = renderer::Material::SmokedCrystal;
                                scene.mini_capsule = renderer::Material::SmokedCrystal;
                                scene.material = renderer::Material::SmokedCrystal;
                                scene.cover_background = island;
                                scene.expanded_cover_background = card;
                                scene.cover_overlay = overlay;
                                scene.acrylic_capsule_opacity = 80.;
                                scene.lyric_age_ms = 1000.;
                                scene.cover_age_ms = 1000.;
                                r.render(&scene, false)?;
                                r.snapshot(&dir.join(format!(
                                    "independent-{mini}-{expanded}-{island}-{card}-{overlay}.png"
                                )))?;
                            }
                        }
                    }
                }
            }
            for frost in [0., 40., 100.] {
                for opacity in [0., 60., 100.] {
                    let mut scene = app.scene();
                    scene.cover_background = false;
                    scene.expanded_cover_background = true;
                    scene.cover_overlay = true;
                    scene.acrylic_card_frost = frost;
                    scene.acrylic_card_opacity = opacity;
                    scene.lyric_age_ms = 1000.;
                    scene.cover_age_ms = 1000.;
                    r.render(&scene, false)?;
                    r.snapshot(&dir.join(format!("acrylic-{frost}-{opacity}.png")))?;
                }
            }
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--m3e-preview") {
            m3e_preview::run(
                &mut app,
                Path::new(args.get(2).ok_or("missing preview directory")?),
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--lyric-marquee-preview") {
            lyric_marquee_preview::run(
                &mut app,
                Path::new(args.get(2).ok_or("missing lyric marquee preview directory")?),
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--square-corners-preview") {
            square_corners_preview::run(
                &mut app,
                Path::new(args.get(2).ok_or("missing square corners preview directory")?),
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s|s=="--resident-preview") {
            resident_preview::run(&mut app,Path::new(args.get(2).ok_or("missing preview directory")?))?;
            let _=DestroyWindow(app.hwnd);return Ok(());
        }
        if args.get(1).is_some_and(|s|s=="--device-data-preview") {
            device_data_preview::run(&mut app,Path::new(args.get(2).ok_or("missing preview directory")?))?;
            let _=DestroyWindow(app.hwnd);return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--a1-preview") || args.get(1).is_some_and(|s| s == "--island-work-preview") {
            let directory = Path::new(args.get(2).ok_or("missing preview directory")?);
            std::fs::create_dir_all(directory)?;
            app.opacity = 1.;
            app.expanded = true;
            app.frame = Frame::expanded();
            app.transition = None;
            app.music_mix = 0.;
            app.settings["IslandMaterial"] = json!("SmokedCrystal");
            app.settings["ClassicCapsuleMaterial"] = json!("SmokedCrystal");
            app.settings["MiniMaterial"] = json!("SmokedCrystal");
            app.settings["MiniExpandedMaterial"] = json!("SmokedCrystal");
            app.layout.card.h = app.card_height();
            app.layout.host.h = app.layout.host.h.max(app.layout.card.h + 72.);
            app.lyric = "为你弹奏萧邦的夜曲".into();
            app.previous_lyric = "一群嗜血的蚂蚁被腐肉所吸引".into();
            app.compact_secondary = "纪念我死去的爱情".into();
            app.snapshot["track"] = json!({
                "title":"夜曲",
                "artist":"周杰伦",
                "durationSeconds":226.,
                "sourceApp":"Netease",
                "sourceId":"preview"
            });
            app.snapshot["isPlaying"] = json!(true);
            app.snapshot["canSeek"] = json!(true);
            let base = app.base.clone();
            app.renderer = None;
            app.layout.set_compact(260., compact::collapsed_height(false));
            for (dpi, name) in [(96., "a1-music-96.png"), (192., "a1-music-dock-192.png")] {
                let scale = dpi / 96.;
                let mut renderer = Renderer::new(
                    app.visual_hwnd,
                    (app.layout.host.w * scale) as u32,
                    (app.layout.host.h * scale) as u32,
                    dpi as f32,
                    &base.join("Assets/Fonts/NotoSansSC.ttf"),
                )?;
                renderer.set_cover(Some(&std::fs::read(base.join("Assets/DemoCover.png"))?))?;
                let mut scene = app.scene();
                scene.music_layout = layout::MusicLayout::SideBySide;
                scene.music_mix = 0.;
                scene.layout_scale = scale;
                scene.title = "夜曲";
                scene.artist = "周杰伦";
                scene.lyric = "为你弹奏萧邦的夜曲";
                scene.previous_context = "一群嗜血的蚂蚁被腐肉所吸引";
                scene.secondary = "纪念我死去的爱情";
                scene.next_context = "";
                scene.playing = true;
                scene.play_shape = 1.;
                scene.animate = false;
                // Seed a real mid-line playback state so production clipping shows the
                // white sung prefix and the subdued unsung suffix.
                scene.highlight = 0.42;
                scene.has_track = true;
                scene.progress = 102. / 226.;
                scene.elapsed = 102.;
                scene.duration = 226.;
                // Preview fixtures may use localized synthetic device/source labels; the
                // production scene only fills these from Core Audio and the real player.
                scene.audio_device = Some("AirPods Pro");
                scene.source_badge = true;
                scene.volume_level = Some(78);
                scene.volume_muted = false;
                scene.lyric_age_ms = 1000.;
                scene.cover_age_ms = 1000.;
                scene.component_count = 1;
                scene.activity_scales = [0.82, 1., 0.74];
                scene.activity_opacity = 1.;
                renderer.render(&scene, false)?;
                renderer.snapshot(&directory.join(name))?;
                scene.frame = Frame::hidden(app.options());
                scene.music_mix = 0.;
                scene.controls_opacity = 0.;
                renderer.render(&scene, false)?;
                renderer.snapshot(&directory.join(format!(
                    "a1-music-compact-{}.png",
                    dpi as u32
                )))?;
                if (dpi as u32) == 192 {
                    // 验证收起态 5 柱音浪随时间与频谱参数真实跳动
                    scene.animate = true;
                    scene.time_ms = 900.;
                    scene.activity_scales = [0.45, 0.95, 0.62];
                    renderer.render(&scene, false)?;
                    renderer.snapshot(&directory.join("a1-music-compact-wave-192.png"))?;

                    // 布局 2：宽幅歌词（Separated），同步更新 app 高度与 dock 位置
                    app.frame = Frame::expanded();
                    app.settings["MusicExpandedLayout"] = json!("Separated");
                    app.music_mix = 1.;
                    app.layout.card.h = app.card_height();
                    {
                        let mut s2 = app.scene();
                        s2.music_layout = layout::MusicLayout::Separated;
                        s2.music_mix = 1.;
                        s2.layout_scale = scale;
                        s2.controls_opacity = 1.;
                        s2.title = "夜曲";
                        s2.artist = "周杰伦";
                        s2.lyric = "为你弹奏萧邦的夜曲";
                        s2.previous_context = "一群嗜血的蚂蚁被腐肉所吸引";
                        s2.secondary = "纪念我死去的爱情";
                        s2.next_context = "";
                        s2.playing = true;
                        s2.play_shape = 1.;
                        s2.animate = true;
                        s2.time_ms = 1240.;
                        s2.highlight = 0.55;
                        s2.has_track = true;
                        s2.progress = 102. / 226.;
                        s2.elapsed = 102.;
                        s2.duration = 226.;
                        s2.audio_device = Some("扬声器 (Realtek)");
                        s2.source_badge = true;
                        s2.volume_level = Some(78);
                        s2.volume_muted = false;
                        s2.lyric_age_ms = 1000.;
                        s2.cover_age_ms = 1000.;
                        s2.component_count = 1;
                        s2.activity_scales = [0.82, 1., 0.74];
                        s2.activity_opacity = 1.;
                        renderer.render(&s2, false)?;
                        renderer.snapshot(&directory.join("a1-music-separated-192.png"))?;
                    }

                    // 布局 3：居中沉浸（LyricFocus），验证顶部对称头组与居中三行大歌词
                    app.settings["MusicExpandedLayout"] = json!("LyricFocus");
                    app.music_mix = 2.;
                    app.layout.card.h = app.card_height();
                    {
                        let mut s3 = app.scene();
                        s3.music_layout = layout::MusicLayout::LyricFocus;
                        s3.music_mix = 2.;
                        s3.layout_scale = scale;
                        s3.controls_opacity = 1.;
                        s3.title = "夜曲";
                        s3.artist = "周杰伦";
                        s3.lyric = "为你弹奏萧邦的夜曲";
                        s3.previous_context = "一群嗜血的蚂蚁被腐肉所吸引";
                        s3.secondary = "纪念我死去的爱情";
                        s3.next_context = "";
                        s3.playing = true;
                        s3.play_shape = 1.;
                        s3.animate = true;
                        s3.time_ms = 2480.;
                        s3.highlight = 0.55;
                        s3.has_track = true;
                        s3.progress = 102. / 226.;
                        s3.elapsed = 102.;
                        s3.duration = 226.;
                        s3.audio_device = Some("AirPods Pro");
                        s3.source_badge = true;
                        s3.volume_level = Some(78);
                        s3.volume_muted = false;
                        s3.lyric_age_ms = 1000.;
                        s3.cover_age_ms = 1000.;
                        s3.component_count = 1;
                        s3.activity_scales = [0.82, 1., 0.74];
                        s3.activity_opacity = 1.;
                        renderer.render(&s3, false)?;
                        renderer.snapshot(&directory.join("a1-music-focus-192.png"))?;
                    }

                    // 验证无逐字涂色（highlight = 0）时，布局 1 仍以明亮暖色凸显当前主句且零 DestOut 白块
                    app.settings["MusicExpandedLayout"] = json!("SideBySide");
                    app.music_mix = 0.;
                    app.layout.card.h = app.card_height();
                    {
                        let mut s4 = app.scene();
                        s4.music_layout = layout::MusicLayout::SideBySide;
                        s4.music_mix = 0.;
                        s4.layout_scale = scale;
                        s4.controls_opacity = 1.;
                        s4.title = "夜曲";
                        s4.artist = "周杰伦";
                        s4.lyric = "共に歩んできたこの道を";
                        s4.previous_context = "今日に 心に 刻んでいこう";
                        s4.secondary = "那些我们一起走过的岁月";
                        s4.next_context = "";
                        s4.playing = true;
                        s4.play_shape = 1.;
                        s4.animate = true;
                        s4.time_ms = 3600.;
                        s4.highlight = 0.;
                        s4.has_track = true;
                        s4.progress = 102. / 226.;
                        s4.elapsed = 102.;
                        s4.duration = 226.;
                        s4.audio_device = Some("扬声器");
                        s4.source_badge = true;
                        s4.volume_level = Some(78);
                        s4.volume_muted = false;
                        s4.lyric_age_ms = 1000.;
                        s4.cover_age_ms = 1000.;
                        s4.component_count = 1;
                        s4.activity_scales = [0.82, 1., 0.74];
                        s4.activity_opacity = 1.;
                        renderer.render(&s4, false)?;
                        renderer.snapshot(&directory.join("a1-music-no-highlight-192.png"))?;
                    }
                }
            }
            std::fs::write(
                directory.join("a1-preview.json"),
                json!({
                    "mode": "offline-production-renderer",
                    "dpi": [96, 192],
                    "timing": {"elapsed": 102., "duration": 226., "highlight": 0.42},
                    "fixture": {"title":"夜曲","artist":"周杰伦","device":"AirPods Pro","source":"Netease"}
                })
                .to_string(),
            )?;
            if args.get(1).is_some_and(|s| s == "--island-work-preview") {
                app.music_queue = None;
                app.todo_work = Default::default();
                island_work_preview(&mut app, directory)?;
            }
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--a1-states-preview") {
            let directory = Path::new(args.get(2).ok_or("missing preview directory")?);
            std::fs::create_dir_all(directory)?;
            app.opacity = 1.;
            app.expanded = true;
            app.frame = Frame::expanded();
            app.transition = None;
            app.settings["IslandMaterial"] = json!("SmokedCrystal");
            app.settings["ClassicCapsuleMaterial"] = json!("SmokedCrystal");
            app.settings["MiniMaterial"] = json!("SmokedCrystal");
            app.settings["MiniExpandedMaterial"] = json!("SmokedCrystal");
            app.settings["DynamicColorHighContrast"] = json!(false);
            app.snapshot["track"] = json!({"title":"夜曲","artist":"周杰伦","durationSeconds":226.,"sourceApp":"Netease","sourceId":"preview"});
            app.snapshot["isPlaying"] = json!(true);
            let base = app.base.clone();
            app.renderer = None;

            let timer_panel = activities::Panel {
                kind: 1,
                title: "番茄专注".into(),
                value: "18:42".into(),
                subtitle: "重构点屿控制中心布局".into(),
                progress: 0.58,
                running: true,
                timer: Some(activities::TimerPresentation {
                    label: "专注".into(),
                    elapsed: "10:58".into(),
                    footnote: "重构点屿控制中心布局".into(),
                    primary: "暂停".into(),
                    expanded_value: "18:42".into(),
                    indefinite: false,
                    elapsed_ms: 658_000,
                }),
                ..Default::default()
            };
            let todo_panel = activities::Panel {
                kind: 2,
                title: "今日待办".into(),
                value: "4 项待办".into(),
                subtitle: "记住重要的小事".into(),
                accent: 0xff4db8ff,
                completed: 2,
                total_items: 4,
                tasks: vec![
                    activities::Task { id: "1".into(), title: "重构点屿控制中心布局".into(), detail: "18:42".into(), color: 0xff4db8ff, snooze: false },
                    activities::Task { id: "2".into(), title: "补全设备低电提醒文案".into(), detail: "16:00".into(), color: 0xffffb35c, snooze: false },
                    activities::Task { id: "3".into(), title: "整理蓝牙外设与耳机连接图标包".into(), detail: "明日".into(), color: 0xffb77cff, snooze: false },
                    activities::Task { id: "4".into(), title: "整理本周设计复盘纪要".into(), detail: "周四".into(), color: 0xff63d891, snooze: false },
                ],
                ..Default::default()
            };
            let update_panel = activities::Panel {
                kind: 3,
                title: "正在下载更新 v5.3.3".into(),
                value: "68%".into(),
                subtitle: "已下载 28.4 MB / 41.8 MB · 14.2 MB/s".into(),
                progress: 0.68,
                running: true,
                accent: 0xff008af3,
                source: "gitcode".into(),
                note: "新增 Nook 液态暗玻璃与底部悬浮切换坞".into(),
                received: "28.4 MB".into(),
                total: "41.8 MB".into(),
                speed: "14.2 MB/s".into(),
                tasks: vec![activities::Task { title: "取消下载".into(), ..Default::default() }],
                ..Default::default()
            };
            let plugin_panel = activities::Panel {
                kind: 4,
                title: "服务器监控".into(),
                value: "99.98%".into(),
                subtitle: "每 30 秒自动同步".into(),
                badge: "API v1".into(),
                blocks: vec![
                    dotisle_domain::plugins::ResolvedBlock { kind: "metric".into(), text: "99.98%".into(), label: "服务在线率".into(), value: 0. },
                    dotisle_domain::plugins::ResolvedBlock { kind: "metric".into(), text: "23 ms".into(), label: "东京节点延迟".into(), value: 0. },
                    dotisle_domain::plugins::ResolvedBlock { kind: "progress".into(), text: "412 / 1000 GB".into(), label: "月度流量配额".into(), value: 0.412 },
                    dotisle_domain::plugins::ResolvedBlock { kind: "text".into(), text: "状态文件 state.json 运行正常".into(), label: String::new(), value: 0. },
                ],
                ..Default::default()
            };
            app.resident.view = resident::View {
                page: resident::Page::Time,
                label: "14:15".into(),
                clock: "14:15".into(),
                cpu: "24%".into(),
                memory: "58%".into(),
                devices: vec![
                    resident::DeviceRow { name: "AirPods Pro".into(), battery: "92%".into() },
                    resident::DeviceRow { name: "MX Master 3S".into(), battery: "64%".into() },
                ],
                ..Default::default()
            };
            let resident_panel = activities::Panel { kind: resident::KIND, ..Default::default() };

            let mut manifest = Vec::new();
            for dpi in [96., 192.] {
                let scale = dpi / 96.;
                let mut renderer = Renderer::new(
                    app.visual_hwnd,
                    (app.layout.host.w * scale) as u32,
                    (app.layout.host.h * scale) as u32,
                    dpi as f32,
                    &base.join("Assets/Fonts/NotoSansSC.ttf"),
                )?;
                renderer.set_cover(None)?;

                let panels: [(&str, &activities::Panel, f64, &str); 4] = [
                    ("timer", &timer_panel, 300., "timer:preview"),
                    ("todo", &todo_panel, 330., "todos"),
                    ("update", &update_panel, 339., "update"),
                    ("plugin", &plugin_panel, 350., "plugin:preview"),
                ];
                for (name, panel, compact_w, selected) in panels {
                    // The dock active capsule follows the real App selection rule,
                    // not a hard-coded Music state, so each tool capture shows the
                    // same module highlight the production window paints.
                    app.selected = selected.into();
                    app.layout.card.w = layout::A1_PANEL_WIDTH;
                    app.layout.card.h = layout::A1_PANEL_HEIGHT;
                    app.layout.card.x = (app.layout.host.w - layout::A1_PANEL_WIDTH) / 2.;
                    app.layout.host.h = app.layout.host.h.max(layout::A1_PANEL_HEIGHT + 72.);
                    let mut scene = app.scene();
                    scene.frame = Frame::expanded();
                    scene.material = renderer::Material::SmokedCrystal;
                    scene.classic_capsule = renderer::Material::SmokedCrystal;
                    scene.mini_capsule = renderer::Material::SmokedCrystal;
                    scene.panel = Some(panel);
                    scene.layout.card.w = layout::A1_PANEL_WIDTH;
                    scene.layout.card.h = layout::A1_PANEL_HEIGHT;
                    scene.layout.card.x = (scene.layout.host.w - layout::A1_PANEL_WIDTH) / 2.;
                    scene.layout_scale = scale;
                    scene.animate = false;
                    scene.component_count = 1;
                    scene.expanded_cover_background = false;
                    scene.cover_overlay = false;
                    if name == "update" {
                        scene.update_phase = "downloading";
                    }
                    renderer.render(&scene, false)?;
                    let expanded_file = format!("a1-{name}-expanded-{dpi:.0}.png");
                    renderer.snapshot(&directory.join(&expanded_file))?;
                    manifest.push(json!({"file": expanded_file, "state": name, "expanded": true, "dpi": dpi,
                        "cardDip": [scene.layout.card.x, scene.layout.card.y, layout::A1_PANEL_WIDTH, layout::A1_PANEL_HEIGHT]}));

                    let mut compact = app.scene();
                    compact.frame = Frame::hidden(app.options());
                    compact.material = renderer::Material::SmokedCrystal;
                    compact.classic_capsule = renderer::Material::SmokedCrystal;
                    compact.mini_capsule = renderer::Material::SmokedCrystal;
                    compact.panel = Some(panel);
                    compact.mini = false;
                    compact.layout.set_compact(compact_w, 40.);
                    compact.layout_scale = scale;
                    compact.animate = false;
                    compact.component_count = 1;
                    if name == "update" {
                        compact.update_phase = "downloading";
                    }
                    renderer.render(&compact, false)?;
                    let compact_file = format!("a1-{name}-compact-{dpi:.0}.png");
                    renderer.snapshot(&directory.join(&compact_file))?;
                    manifest.push(json!({"file": compact_file, "state": name, "expanded": false, "dpi": dpi,
                        "cardDip": [compact.layout.capsule.x, compact.layout.capsule.y, compact.layout.capsule.w, compact.layout.capsule.h]}));
                }

                app.selected = resident::ID.into();
                app.layout.card.w = layout::A1_PANEL_WIDTH;
                app.layout.card.h = layout::A1_PANEL_HEIGHT;
                app.layout.card.x = (app.layout.host.w - layout::A1_PANEL_WIDTH) / 2.;
                let mut resident_scene = app.scene();
                resident_scene.frame = Frame::expanded();
                resident_scene.material = renderer::Material::SmokedCrystal;
                resident_scene.classic_capsule = renderer::Material::SmokedCrystal;
                resident_scene.mini_capsule = renderer::Material::SmokedCrystal;
                resident_scene.panel = Some(&resident_panel);
                resident_scene.layout.card.w = layout::A1_PANEL_WIDTH;
                resident_scene.layout.card.h = layout::A1_PANEL_HEIGHT;
                resident_scene.layout.card.x = (resident_scene.layout.host.w - layout::A1_PANEL_WIDTH) / 2.;
                resident_scene.layout_scale = scale;
                resident_scene.animate = false;
                resident_scene.component_count = 1;
                renderer.render(&resident_scene, false)?;
                renderer.snapshot(&directory.join(format!("a1-resident-expanded-{dpi:.0}.png")))?;
                manifest.push(json!({"file": format!("a1-resident-expanded-{dpi:.0}.png"), "state": "resident", "expanded": true, "dpi": dpi,
                    "cardDip": [resident_scene.layout.card.x, resident_scene.layout.card.y, layout::A1_PANEL_WIDTH, layout::A1_PANEL_HEIGHT]}));

                for (name, page, width) in [("resident-time", resident::Page::Time, 136.), ("resident-system", resident::Page::System, 238.)] {
                    app.resident.view.page = page;
                    let mut compact = app.scene();
                    compact.frame = Frame::hidden(app.options());
                    compact.material = renderer::Material::SmokedCrystal;
                    compact.classic_capsule = renderer::Material::SmokedCrystal;
                    compact.mini_capsule = renderer::Material::SmokedCrystal;
                    compact.panel = Some(&resident_panel);
                    compact.mini = false;
                    compact.layout.set_compact(width, 40.);
                    compact.layout_scale = scale;
                    compact.animate = false;
                    compact.component_count = 1;
                    renderer.render(&compact, false)?;
                    renderer.snapshot(&directory.join(format!("a1-{name}-compact-{dpi:.0}.png")))?;
                    manifest.push(json!({"file": format!("a1-{name}-compact-{dpi:.0}.png"), "state": name, "expanded": false, "dpi": dpi,
                        "cardDip": [compact.layout.capsule.x, compact.layout.capsule.y, compact.layout.capsule.w, compact.layout.capsule.h]}));
                }

                // Real compact music capsules for the states shown in 01/01b:
                // dual activity (title + artist), single lyric, long CJK and
                // empty. These run through the production renderer and use the
                // real default compact width (260 DIP); no synthetic pill paint.
                app.selected = "music".into();
                app.panel = None;
                renderer.set_cover(Some(&std::fs::read(base.join("Assets/DemoCover.png"))?))?;
                let music_states = [
                    ("dual", "夜曲", "周杰伦", "为你弹奏萧邦的夜曲", ""),
                    ("single-lyric", "", "", "为你弹奏萧邦的夜曲", ""),
                    ("bilingual", "夜曲", "", "为你弹奏萧邦的夜曲", "纪念我死去的爱情"),
                    ("long-cjk", "夜曲——为一段很长很长的中文标题而作", "周杰伦与维也纳交响乐团", "为你弹奏萧邦的夜曲", ""),
                    ("empty", "", "", "", ""),
                ];
                for (name, title, artist, lyric, secondary) in music_states {
                    app.snapshot["track"] = json!({
                        "title": title,
                        "artist": artist,
                        "durationSeconds": 226.,
                        "sourceApp": "Netease",
                        "sourceId": "preview"
                    });
                    app.snapshot["isPlaying"] = json!(name != "empty");
                    app.lyric = lyric.into();
                    app.compact_secondary = secondary.into();
                    let mut compact = app.scene();
                    compact.frame = Frame::hidden(app.options());
                    compact.material = renderer::Material::SmokedCrystal;
                    compact.classic_capsule = renderer::Material::SmokedCrystal;
                    compact.mini_capsule = renderer::Material::SmokedCrystal;
                    compact.panel = None;
                    compact.mini = false;
                    let compact_h = if secondary.is_empty() { 40. } else { 46. };
                    compact.layout.set_compact(260., compact_h);
                    compact.layout_scale = scale;
                    compact.animate = false;
                    compact.text_color = 0xffffffff;
                    compact.cover_opacity = if name == "empty" { 0. } else { 1. };
                    compact.controls_opacity = 0.;
                    compact.component_count = 1;
                    renderer.render(&compact, false)?;
                    let file = format!("a1-music-compact-{name}-{dpi:.0}.png");
                    renderer.snapshot(&directory.join(&file))?;
                    manifest.push(json!({"file": file, "state": format!("music-compact-{name}"), "expanded": false, "dpi": dpi,
                        "cardDip": [compact.layout.capsule.x, compact.layout.capsule.y, compact.layout.capsule.w, compact.layout.capsule.h],
                        "fixture": {"title": title, "artist": artist, "lyric": lyric, "secondary": secondary}}));
                }
            }
            std::fs::write(
                directory.join("a1-states-manifest.json"),
                serde_json::to_string_pretty(&json!({
                    "mode": "offline-production-renderer-real-app-state",
                    "dpi": [96, 192],
                    "referenceToolCardDip": [442, 213],
                    "musicCardDip": [lyric_core::island_layout::CARD_WIDTH, lyric_core::island_layout::CARD_HEIGHT],
                    "states": manifest,
                }))?,
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--a1-transition-preview") {
            let directory = Path::new(args.get(2).ok_or("missing preview directory")?);
            std::fs::create_dir_all(directory)?;
            app.opacity = 1.;
            app.expanded = true;
            app.frame = Frame::expanded();
            app.transition = None;
            app.music_mix = 0.;
            app.settings["Animation"] = json!(true);
            app.settings["IslandMaterial"] = json!("SmokedCrystal");
            app.settings["ClassicCapsuleMaterial"] = json!("SmokedCrystal");
            app.settings["MiniMaterial"] = json!("SmokedCrystal");
            app.settings["MiniExpandedMaterial"] = json!("SmokedCrystal");
            app.layout.card.h = app.card_height();
            app.layout.host.h = app.layout.host.h.max(app.layout.card.h + 72.);
            app.snapshot["track"] = json!({
                "title":"夜曲",
                "artist":"周杰伦",
                "durationSeconds":226.,
                "sourceApp":"Netease",
                "sourceId":"preview"
            });
            app.snapshot["isPlaying"] = json!(true);
            app.snapshot["canSeek"] = json!(true);
            app.lyric = "为你弹奏萧邦的夜曲".into();
            app.previous_lyric = "一群嗜血的蚂蚁被腐肉所吸引".into();
            app.compact_secondary = "纪念我死去的爱情".into();
            let base = app.base.clone();
            app.renderer = None;
            let cover = std::fs::read(base.join("Assets/DemoCover.png"))?;
            let mut manifest: Vec<serde_json::Value> = Vec::new();
            let o = app.options();
            let opening = Transition::new(true, Frame::hidden(o), o, Frame::default(), false);
            let opening_points = [
                ("opening-000", 0.),
                ("opening-120", 120.),
                ("opening-220", 220.),
                ("opening-mid", opening.duration_ms * 0.36),
                ("opening-360", 360_f64.min(opening.duration_ms * 0.82)),
                ("opening-settled", opening.duration_ms),
            ];
            let reversal_from = opening.sample(opening.duration_ms * 0.45);
            let reversal_speed = opening.velocity(opening.duration_ms * 0.45);
            let closing = Transition::new(false, reversal_from, o, reversal_speed, false);
            let reversal_points = [
                ("reversal-000", 0.),
                ("reversal-050", 50.),
                ("reversal-100", 100.),
                ("reversal-160", 160.),
                ("reversal-220", 220.),
                ("reversal-340", 340_f64.min(closing.duration_ms)),
            ];
            let mut switch_offsets: Vec<(String, f64, f64)> = Vec::new();
            for dpi in [96., 192.] {
                let scale = dpi / 96.;
                let mut renderer = Renderer::new(
                    app.visual_hwnd,
                    (app.layout.host.w * scale) as u32,
                    (app.layout.host.h * scale) as u32,
                    dpi as f32,
                    &base.join("Assets/Fonts/NotoSansSC.ttf"),
                )?;
                renderer.set_cover(Some(&cover))?;
                app.selected = "music".into();
                app.panel = None;
                app.previous_panel = None;
                app.switching = false;
                app.slide.set(0.);
                app.expanded = true;
                app.transition = Some(opening);
                for (name, ms) in opening_points {
                    app.frame = opening.sample(ms);
                    a1_shot(
                        &app, &mut renderer, directory,
                        &format!("a1-transition-{dpi:.0}-{name}.png"),
                        "opening", ms, dpi, "夜曲", "周杰伦", Some("AirPods Pro"), &mut manifest,
                    )?;
                }
                app.transition = None;
                app.frame = Frame::expanded();
                a1_shot(
                    &app, &mut renderer, directory,
                    &format!("a1-transition-{dpi:.0}-settled-music.png"),
                    "settled", opening.duration_ms, dpi, "夜曲", "周杰伦", Some("AirPods Pro"), &mut manifest,
                )?;
                // Reversal from a sampled opening position with its real velocity.
                app.expanded = false;
                app.transition = Some(closing);
                for (name, ms) in reversal_points {
                    app.frame = closing.sample(ms);
                    a1_shot(
                        &app, &mut renderer, directory,
                        &format!("a1-transition-{dpi:.0}-{name}.png"),
                        "reversal", ms, dpi, "夜曲", "周杰伦", Some("AirPods Pro"), &mut manifest,
                    )?;
                }
                // A real dock-driven module switch: music card slides out,
                // todos card slides in, as the previous card exits.
                app.expanded = true;
                app.frame = Frame::expanded();
                app.transition = None;
                app.selected = "music".into();
                app.panel = None;
                app.previous_panel = None;
                app.components = vec!["music".into(), "todos".into()];
                app.select_component("todos", 1);
                switch_offsets.clear();
                switch_offsets.push(("switch-000".into(), 0., app.slide.value));
                for step in 1..=4 {
                    app.slide.tick(0.05);
                    switch_offsets.push((format!("switch-{step:03}"), step as f64 * 50., app.slide.value));
                }
                for (name, elapsed_ms, offset) in &switch_offsets {
                    let saved = app.slide.value;
                    app.slide.set(*offset);
                    a1_shot(
                        &app, &mut renderer, directory,
                        &format!("a1-transition-{dpi:.0}-{name}.png"),
                        "module-switch", *elapsed_ms, dpi, "夜曲", "周杰伦", Some("AirPods Pro"), &mut manifest,
                    )?;
                    app.slide.set(saved);
                }
                app.slide.set(0.);
                app.switching = false;
                a1_shot(
                    &app, &mut renderer, directory,
                    &format!("a1-transition-{dpi:.0}-settled-todo.png"),
                    "settled", 0., dpi, "夜曲", "周杰伦", Some("AirPods Pro"), &mut manifest,
                )?;
                app.selected = "music".into();
                app.panel = None;
                app.switching = false;
                // Long CJK text still elides inside the measured title/device rails.
                a1_shot(
                    &app, &mut renderer, directory,
                    &format!("a1-transition-{dpi:.0}-settled-long-cjk.png"),
                    "settled-long", 0., dpi,
                    "夜曲——为你弹奏萧邦的夜曲（现场版）", "周杰伦",
                    Some("AirPods Pro（周杰伦的 AirPods Pro）"), &mut manifest,
                )?;
                // Missing artwork and missing device: no invented fallback text.
                renderer.set_cover(None)?;
                a1_shot(
                    &app, &mut renderer, directory,
                    &format!("a1-transition-{dpi:.0}-settled-no-cover-device.png"),
                    "settled-missing", 0., dpi, "夜曲", "周杰伦", None, &mut manifest,
                )?;
                renderer.set_cover(Some(&cover))?;
                // Narrow floating host with the card flush to each screen edge margin.
                let saved_host = app.layout.host;
                let saved_card = app.layout.card;
                app.layout.host.w = 560.;
                app.layout.host.h = 332.;
                app.layout.card.x = 12.;
                app.layout.card.h = app.card_height();
                app.expanded = true;
                app.frame = Frame::expanded();
                app.transition = None;
                app.selected = "music".into();
                app.panel = None;
                drop(renderer);
                let mut edge_renderer = Renderer::new(
                    app.visual_hwnd,
                    (app.layout.host.w * scale) as u32,
                    (app.layout.host.h * scale) as u32,
                    dpi as f32,
                    &base.join("Assets/Fonts/NotoSansSC.ttf"),
                )?;
                edge_renderer.set_cover(Some(&cover))?;
                a1_shot(
                    &app, &mut edge_renderer, directory,
                    &format!("a1-transition-{dpi:.0}-narrow-left.png"),
                    "narrow-left", 0., dpi, "夜曲", "周杰伦", Some("AirPods Pro"), &mut manifest,
                )?;
                app.layout.card.x = app.layout.host.w - app.layout.card.w - 12.;
                a1_shot(
                    &app, &mut edge_renderer, directory,
                    &format!("a1-transition-{dpi:.0}-narrow-right.png"),
                    "narrow-right", 0., dpi, "夜曲", "周杰伦", Some("AirPods Pro"), &mut manifest,
                )?;
                app.layout.host = saved_host;
                app.layout.card = saved_card;
            }
            std::fs::write(
                directory.join("a1-transition-frames.json"),
                serde_json::to_string_pretty(&json!({
                    "mode": "offline-production-renderer-real-app-state",
                    "dpi": [96, 192],
                    "opening_duration_ms": opening.duration_ms,
                    "reversal_duration_ms": closing.duration_ms,
                    "frames": manifest,
                }))?,
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if args.get(1).is_some_and(|s| s == "--integration-preview") {
            let directory = Path::new(args.get(2).ok_or("missing directory")?);
            std::fs::create_dir_all(directory)?;
            app.opacity = 1.;
            app.frame = Frame::expanded();
            app.lyric = "最後の最後に答え合わせをしよう".into();
            let base = app.base.clone();
            app.renderer = None;
            for dpi in [96., 144., 192.] {
                let scale = dpi / 96.;
                let mut renderer = Renderer::new(
                    app.visual_hwnd,
                    (app.layout.host.w * scale) as u32,
                    (app.layout.host.h * scale) as u32,
                    dpi as f32,
                    &base.join("Assets/Fonts/NotoSansSC.ttf"),
                )?;
                renderer.set_cover(Some(&std::fs::read(base.join("Assets/DemoCover.png"))?))?;
                for (name, mix) in [("side", 0.), ("separated", 1.), ("focus", 2.)] {
                    app.music_mix = mix;
                    app.layout.card.h = app.card_height();
                    let mut scene = app.scene();
                    scene.music_layout = if mix > 1.5 {
                        layout::MusicLayout::LyricFocus
                    } else if mix > 0.5 {
                        layout::MusicLayout::Separated
                    } else {
                        layout::MusicLayout::SideBySide
                    };
                    scene.layout_scale = scale;
                    scene.lyric_age_ms = 1000.;
                    scene.title = "ハウル";
                    scene.artist = "LiSA";
                    scene.secondary = "在最后的最后来核对答案吧";
                    scene.highlight = 0.55;
                    scene.component_count = 1;
                    renderer.render(&scene, false)?;
                    renderer.snapshot(&directory.join(format!("music-{name}-{dpi:.0}.png")))?;
                }
                renderer.set_cover(Some(&std::fs::read(
                    base.join("Assets/DeviceIcons/headphones-128.png"),
                )?))?;
                app.music_mix = 1.;
                app.layout.card.h = app.card_height();
                for ms in [0., 60., 120., 140., 180., 240., 280.] {
                    let mut scene = app.scene();
                    scene.cover_age_ms = ms;
                    scene.layout_scale = scale;
                    scene.lyric_age_ms = 1000.;
                    renderer.render(&scene, false)?;
                    renderer
                        .snapshot(&directory.join(format!("cover-flip-{dpi:.0}-{ms:03.0}.png")))?;
                }
                app.layout.card.h = app.card_height();
                let mut clocks = timers::Store::new(PathBuf::new());
                for (name, value) in [
                    ("timer", json!({"mode":"countdown","duration":300})),
                    ("stopwatch", json!({"mode":"stopwatch"})),
                    ("pomodoro", json!({"mode":"pomodoro","focus":1500})),
                    (
                        "workflow",
                        json!({"mode":"workflow","stages":[{"name":"专注","seconds":1500},{"name":"休息","seconds":300}]}),
                    ),
                ] {
                    let id = clocks.create(&value).unwrap();
                    let t = clocks.items.iter_mut().find(|t| t.id == id).unwrap();
                    t.elapsed_ms = if name == "stopwatch" { 3830 } else { 5000 };
                    let panel = t.panel();
                    let mut scene = app.scene();
                    scene.layout_scale = scale;
                    scene.panel = Some(&panel);
                    scene.component_count = 1;
                    renderer.render(&scene, false)?;
                    renderer.snapshot(&directory.join(format!("island-{name}-{dpi:.0}.png")))?;
                }
                app.layout.card.h = app.card_height();
                app.updates.state = json!({"phase":"downloading","version":"演示","percent":43,"receivedBytes":4300000,"totalBytes":10000000});
                let panel = app.updates.panel();
                let mut scene = app.scene();
                scene.layout_scale = scale;
                scene.panel = Some(&panel);
                scene.component_count = 1;
                renderer.render(&scene, false)?;
                renderer.snapshot(&directory.join(format!("update-{dpi:.0}.png")))?;
                app.updates.state = json!({"phase":"available","version":"演示","message":"下载后由你确认安装；未确认不会重启，现有数据与设置会完整保留。"});
                let panel = app.updates.panel();
                let mut scene = app.scene();
                scene.layout_scale = scale;
                scene.panel = Some(&panel);
                scene.component_count = 1;
                renderer.render(&scene, false)?;
                renderer.snapshot(&directory.join(format!("update-available-{dpi:.0}.png")))?;
                for kind in [
                    devices::Kind::Usb,
                    devices::Kind::Volume,
                    devices::Kind::Phone,
                    devices::Kind::Headphones,
                    devices::Kind::Speaker,
                    devices::Kind::Gamepad,
                    devices::Kind::Mouse,
                    devices::Kind::Keyboard,
                ] {
                    let notice = devices::Event::new(
                        "preview".into(),
                        kind,
                        true,
                        format!("{} · 示例设备", kind.label()),
                    )
                    .notice();
                    let mut scene = app.scene();
                    scene.layout_scale = scale;
                    scene.notification = Some(&notice);
                    scene.notification_rect = Rect::new(24., 24., 440., 110.);
                    scene.notification_radius = 26.;
                    scene.notification_mix = 1.;
                    renderer.render(&scene, false)?;
                    renderer
                        .snapshot(&directory.join(format!("device-{}-{dpi:.0}.png", kind.key())))?;
                }
            }
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if icon_mode {
            icon_preview(&mut app, Path::new(args.get(2).ok_or("missing directory")?))?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if font_mode {
            let report = app.renderer.as_mut().unwrap().verify_font()?;
            std::fs::write(
                args.get(2).ok_or("missing font report path")?,
                serde_json::to_vec_pretty(&report)?,
            )?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if tool_mode {
            tools_preview(&mut app, Path::new(args.get(2).ok_or("missing directory")?))?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if notice_mode {
            notification_preview(&mut app, Path::new(args.get(2).ok_or("missing directory")?))?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if preview_mode {
            preview(&mut app, Path::new(args.get(2).ok_or("missing directory")?))?;
            let _ = DestroyWindow(app.hwnd);
            return Ok(());
        }
        if !app.demo
            && !args.iter().any(|a| a == "--startup")
            && std::env::var_os("LYRICISLAND_TEST_PIPE").is_none()
            && !app.base.join("Portable.json").is_file()
            && !app.base.join("Installed.json").exists()
            && app.base.join("OtaInstall.json").exists()
            && app.base.join("DotIsle.Setup.exe").exists()
        {
            let offered = app
                .data
                .join(format!("install-offer-{}.txt", DISPLAY_VERSION));
            if !offered.exists() {
                let _ = std::fs::create_dir_all(&app.data);
                if std::process::Command::new(app.base.join("DotIsle.Setup.exe"))
                    .arg(format!("/MIGRATEDATA={}", app.data.display()))
                    .spawn()
                    .is_ok()
                {
                    let _ = std::fs::write(offered, b"offered");
                }
            }
        }
        tray(&app)?;
        let pipe = std::env::var("LYRICISLAND_TEST_PIPE")
            .unwrap_or_else(|_| "LyricIsland.Native.Settings.v1".into());
        app._server = Some(Server::new(&pipe, settings_callback));
        if should_open_tutorial(
            app.demo,
            std::env::var_os("LYRICISLAND_TEST_PIPE").is_some(),
            app.flag("GesturePracticeSeen", false),
        ) {
            app.show_settings_page("gestureTutorial");
        }
        app.greeting_pending = app.flag("StartupGreetingEnabled", true)
            && !app.demo
            && std::env::var_os("LYRICISLAND_TEST_PIPE").is_none()
            && !args.iter().any(|s| s == "--expanded");
        if args.iter().any(|s| s == "--expanded") {
            app.held = true;
            app.retarget(true)
        }
        let until = args
            .iter()
            .position(|s| s == "--run-ms")
            .and_then(|i| args.get(i + 1))
            .and_then(|s| s.parse::<u64>().ok())
            .map(|ms| Instant::now() + Duration::from_millis(ms));
        drop(app);
        let pacing_hwnd = owner.borrow().visual_hwnd;
        let mut pacer = frame_pacing::FramePacer::new(pacing_hwnd);
        let mut msg = MSG::default();
        'events: loop {
            while PeekMessageW(&mut msg, None, 0, 0, PM_REMOVE).as_bool() {
                if msg.message == WM_QUIT {
                    break 'events;
                }
                let _ = TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            let mut app = owner.borrow_mut();
            if until.is_some_and(|t| Instant::now() >= t) {
                let _ = DestroyWindow(app.hwnd);
                break;
            }
            let pace_island = !app.island_suppressed() && !app.foreground_fullscreen;
            let popup_active = app.bottom_osd.visible() || app.top_popup.visible();
            let glow_active = pace_island && app.flag("Animation", true) && app.glow.active();
            let animating = popup_active || pace_island && (glow_active
                || app.feedback_moving
                || app.drag_moving
                || app
                    .renderer
                    .as_ref()
                    .is_some_and(|r| r.colors_moving(app.start.elapsed().as_secs_f64()))
                || app.switching
                || app.swipe.is_some_and(|s| s.active)
                || app.panel.as_ref().is_some_and(|p| p.running)
                || app.banner.visible()
                || app.osd_banner.visible()
                || app.alerts.visible()
                || app.island_morph.active()
                || app.compact_size.moving()
                || app.flag("Animation", true) && (app.compact_translation_motion.moving() || app.card_translation_motion.moving())
                || app.opacity > 0.001
                    && (app.snapshot["isPlaying"] == true || app.auxiliary_state().0)
                    && app.flag("Animation", true)
                || app.transition.is_some()
                || app.music_start.is_some()
                || app.custom_from.is_some()
                || (app.opacity - app.fade_to).abs() > 0.00001
                || app.lyric_start.elapsed() < Duration::from_millis(250)
                || app.lyric_marquee_active());
            // Pace before drawing: Present(1) already waits for the compositor, so
            // this only spends what is left of the frame budget.
            // Only an interaction, a transition, a fade or an arriving lyric needs the panel
            // rate. Steady playback waits on the capped interval, so the loop itself stops
            // waking a 144 Hz panel 144 times a second.
            let interactive = popup_active || animating && (glow_active
                || app.liquid_timer_visible()
                || app.feedback_moving
                || app.drag_moving
                || app.transition.is_some()
                || app.music_start.is_some()
                || app.custom_from.is_some()
                || app.island_morph.active()
                || app.compact_size.moving()
                || app.flag("Animation", true) && (app.compact_translation_motion.moving() || app.card_translation_motion.moving())
                || app.swipe.is_some_and(|s| s.active)
                || app.dragging.is_some()
                || (app.opacity - app.fade_to).abs() > 0.00001
                || app.banner.visible()
                || app.osd_banner.visible()
                || app.alerts.visible()
                || app.switching
                || app.lyric_start.elapsed() < Duration::from_millis(250)
                || app.lyric_marquee_active());
            if animating {
                if interactive {
                    pacer.wait();
                } else {
                    pacer.wait_interval(frame_pacing::continuous_interval());
                }
            }
            if let Err(e) = app.tick() {
                app.error = Some(e.to_string());
                io::log(&app.data.join("Logs"), "NATIVE_RENDER", &e.to_string());
                if let Err(recovery) = app.position() {
                    return Err(recovery.into());
                }
            }
            // Present(1) already synchronizes rendering to the display. Waiting for
            // DwmFlush here as well would introduce a second refresh interval.
            if !animating {
                // The 16 ms poll serves interaction and playback polling. A fully hidden
                // island with nothing scheduled has neither, so it settles into a slow
                // heartbeat instead of waking the loop sixty times a second forever.
                let idle = app.island_suppressed() || (app.opacity <= 0.001 || (app.resident_idle() && !app.cursor_inside && app.pressed == 0))
                    && !app.expanded && !app.held && app.dragging.is_none()
                    && !app.drag_moving
                    && !app.banner.visible()
                    && !app.osd_banner.visible()
                    && !app.alerts.visible()
                    && !app.alerts.pending()
                    && !app.bottom_osd.visible()
                    && app.queue.is_empty()
                    && !app.timers.items.iter().any(|t| t.running);
                let _ = MsgWaitForMultipleObjectsEx(
                    None,
                    if idle { 125 } else if app.foreground_fullscreen { 32 } else { 16 },
                    QS_ALLINPUT,
                    MWMO_INPUTAVAILABLE,
                );
            }
        }
        let app = owner.borrow();
        if let Some(b) = &app.backend {
            b.close();
        }
        if let Some(server) = &app._server {
            server.close();
        }
        let _ = CloseHandle(mutex);
        CoUninitialize();
        Ok(())
    }
}
fn should_open_tutorial(demo: bool, test: bool, seen: bool) -> bool {
    !demo && !test && !seen
}
#[cfg(test)]
mod login_tests {
    #[test]
    fn practice_is_required_once_in_normal_launches() {
        assert!(super::should_open_tutorial(false, false, false));
        assert!(!super::should_open_tutorial(false, false, true));
        assert!(!super::should_open_tutorial(true, false, false));
        assert!(!super::should_open_tutorial(false, true, false));
    }
}
fn main() {
    let previous = std::panic::take_hook();
    std::panic::set_hook(Box::new(move |info| {
        let base = std::env::current_exe()
            .ok()
            .and_then(|p| p.parent().map(Path::to_path_buf))
            .unwrap_or_default();
        let report = format!("{}\n{}", info, std::backtrace::Backtrace::force_capture());
        if std::fs::write(base.join("native-panic.txt"), &report).is_err() {
            let path = io::data_directory().join("Logs");
            let _ = std::fs::create_dir_all(&path);
            let _ = std::fs::write(path.join("native-panic.txt"), report);
        }
        previous(info);
    }));
    if let Err(e) = run() {
        let base = std::env::current_exe()
            .ok()
            .and_then(|p| p.parent().map(Path::to_path_buf))
            .unwrap_or_default();
        let _ = std::fs::write(base.join("native-error.txt"), e.to_string());
        std::process::exit(1)
    }
}

#[cfg(test)]
mod interaction_tests {
    use super::*;
    #[test]
    fn rounded_hit_testing_survives_degenerate_morph_endpoints() {
        let r = Rect::new(100., 24., 300., 12.55065091416845);
        assert!(inside_round_rect(r, 30., 250., 30.275325457084225));
        for height in [14., 20., 24., 110., 120., 220.] {
            for i in 0..12000 {
                let p = i as f64 / 11999.;
                let mut layout = Layout::new(260.);
                layout.capsule.h = height;
                layout.card.h = 120.;
                let (r, rad) = layout.morph_shape(p, 30.);
                assert!(inside_round_rect(r, rad, r.x + r.w / 2., r.y + r.h / 2.));
                assert!(!inside_round_rect(r, rad, r.x - 1., r.y));
            }
        }
        assert!(!inside_round_rect(r, f64::NAN, 250., 30.));
    }
    fn app() -> App {
        App::new(PathBuf::new(), PathBuf::new(), true)
    }

    #[test]
    fn preview_does_not_reuse_a_previous_process_cover_with_the_same_version() {
        let mut island = app();
        island.data = std::env::temp_dir().join(format!("dotisle-cover-review-{}", std::process::id()));
        let cache = island.data.join("Cache/MusicPreview");
        std::fs::create_dir_all(&cache).unwrap();
        let file = cache.join(format!("cover-{}.png", island.cover_version));
        std::fs::write(&file, b"old").unwrap();
        assert_eq!(island.music_preview()["coverPath"], "");
        island.cover_preview = Some(file.clone());
        assert_eq!(island.music_preview()["coverPath"], json!(file));
        std::fs::remove_file(file).unwrap();
        assert_eq!(island.music_preview()["coverPath"], "");
        std::fs::remove_dir(cache).unwrap();
        std::fs::remove_dir(island.data.join("Cache")).unwrap();
        std::fs::remove_dir(&island.data).unwrap();
    }

    #[test]
    #[ignore = "requires a Windows GPU and bundled fonts"]
    fn expanded_music_light_frames() {
        let mut app = app();
        app.opacity = 1.;
        app.frame = Frame::expanded();
        app.transition = None;
        app.expanded = true;
        app.selected = "music".into();
        app.settings["IslandMaterial"] = json!("SmokedCrystal");
        app.settings["MusicExpandedLayout"] = json!("SideBySide");
        app.music_mix = 0.;
        app.rebuild_layout();
        let assets = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../Assets");
        let width = (app.layout.host.w * 1.5).ceil() as u32;
        let height = (app.layout.host.h * 1.5).ceil() as u32;
        let window = unsafe {
            CreateWindowExW(WINDOW_EX_STYLE(0), w!("STATIC"), w!("DotIsle light test"), WS_POPUP,
                0, 0, width as i32, height as i32, None, None, None, None).unwrap()
        };
        let mut renderer = unsafe {
            let mut renderer = Renderer::new(window, width, height, 144., &assets.join("Fonts/NotoSansSC.ttf")).unwrap();
            renderer.set_cover(Some(&std::fs::read(assets.join("DeviceIcons/headphones-128.png")).unwrap())).unwrap();
            renderer.set_cover(Some(&std::fs::read(assets.join("DemoCover.png")).unwrap())).unwrap();
            renderer
        };
        let mut scene = app.scene();
        scene.layout_scale = 1.5;
        scene.controls_opacity = 1.;
        scene.preset_enter = 1.;
        scene.animate = true;
        scene.playing = true;
        scene.has_track = true;
        scene.play_shape = 1.;
        scene.progress = 159. / 258.;
        scene.elapsed = 159.;
        scene.duration = 258.;
        scene.title = "City Lights";
        scene.artist = "DotIsle";
        scene.lyric = "晚风掠过海岸线";
        scene.has_lyric = true;
        scene.lyric_age_ms = 1000.;
        let mut capture = |name: &str, scene: &renderer::Scene<'_>| {
            let png = renderer.capture_layout_frame(scene).unwrap();
            if let Some(path) = std::env::var_os("DOTISLE_LIGHT_EVIDENCE") {
                std::fs::create_dir_all(&path).unwrap();
                std::fs::write(Path::new(&path).join(format!("{name}.png")), &png).unwrap();
            }
            image::load_from_memory(&png).unwrap().into_rgba8()
        };
        if std::env::var_os("DOTISLE_LIGHT_EVIDENCE").is_some() {
            for index in 0..=30 {
                scene.cover_age_ms = f64::from(index) * 1000. / 30.;
                capture(&format!("frame-{index:02}"), &scene);
            }
        }
        let mut frames = Vec::new();
        for age in [0., 70., 140., 240., 450., 820.] {
            scene.cover_age_ms = age;
            frames.push(capture(&format!("switch-{age:03}"), &scene));
        }
        let pixel = |frame: &image::RgbaImage, left: f64, top: f64| {
            frame.get_pixel(((app.layout.card.x + left) * 1.5) as u32, ((app.layout.card.y + top) * 1.5) as u32)[0]
        };
        assert!(pixel(&frames[2], 12., 48.) > pixel(&frames[5], 12., 48.).saturating_add(20));
        scene.animate = false;
        scene.cover_age_ms = 140.;
        let still = capture("animation-off", &scene);
        assert_eq!(pixel(&still, 12., 48.), pixel(&frames[5], 12., 48.));
        scene.animate = true;
        scene.cover_age_ms = 820.;
        scene.progress_glow = false;
        let plain = capture("glow-off", &scene);
        let track = app.music_geometry().track;
        let tail = track.x + track.w * scene.progress - 18.;
        assert!(pixel(&frames[5], tail, track.y - 3.) > pixel(&plain, tail, track.y - 3.));
        scene.transport_theme = dotisle_render::transport::TransportTheme::Halo;
        assert!(plain != capture("halo", &scene));
        drop(renderer);
        unsafe { DestroyWindow(window).unwrap(); }
    }

    #[test]
    fn plain_music_card_cover_does_not_open_queue() {
        let mut a = app();
        a.opacity = 1.;
        a.frame = Frame::expanded();
        a.transition = None;
        a.expanded = true;
        a.selected = "music".into();
        a.settings["IslandMaterial"] = json!("SmokedCrystal");
        a.settings["MusicExpandedLayout"] = json!("SideBySide");
        a.settings["IslandSizeMode"] = json!("Classic");
        a.music_mix = 0.;
        let g = a.music_geometry();
        for (id, r) in g.buttons {
            assert!(!r.contains(g.cover.x, g.cover.y) || id == 1);
        }
        assert_eq!(a.music_queue_hit(g.cover.x + 4., g.cover.y + 4.), 0);
    }
    #[test]
    fn queue_uses_the_same_shell_and_never_paints_placeholder_rows() {
        let mut a = app();
        a.opacity = 1.;
        a.frame = Frame::expanded();
        a.transition = None;
        a.expanded = true;
        a.selected = "music".into();
        a.settings["IslandMaterial"] = json!("SmokedCrystal");
        a.settings["MusicExpandedLayout"] = json!("SideBySide");
        a.settings["IslandSizeMode"] = json!("Classic");
        a.music_mix = 0.;
        let card_before = (a.card_width(), a.card_height());
        a.music_queue_open();
        let g = island_work::music_queue_geometry();
        // Opening the queue replaces the content inside the same shell.
        assert_eq!((a.card_width(), a.card_height()), (g.width, g.height));
        assert_eq!((a.card_width(), a.card_height()), card_before);
        let queue = a.music_queue.as_ref().unwrap();
        assert!(queue.items.is_empty(), "no provider, so no rows");
        assert_eq!(queue.status, island_work::MusicQueueStatus::Unavailable);
        // Hit testing is gated for 220 ms after the card opens, so the surface cannot
        // be clicked while it is still arriving.
        assert_eq!(a.music_queue_hit(g.back.x + 4., g.back.y + 4.), 0);
        a.music_queue_at = Instant::now() - Duration::from_millis(400);
        // The primary action is dead without a source; back always works.
        assert_eq!(a.music_queue_hit(g.open.x + 4., g.open.y + 4.), 0);
        assert_eq!(a.music_queue_hit(g.back.x + 4., g.back.y + 4.), island_work::MUSIC_QUEUE_BACK);
        a.music_queue.as_mut().unwrap().source_id = "preview".into();
        assert_eq!(a.music_queue_hit(g.open.x + 4., g.open.y + 4.), island_work::MUSIC_QUEUE_OPEN);
        a.music_queue_back();
        assert!(a.music_queue.is_none());
        assert_eq!((a.card_width(), a.card_height()), card_before);
    }




    #[test]
    fn module_switch_never_hits_settled_targets_before_the_slide_finishes() {
        let mut a = app();
        a.opacity = 1.;
        a.expanded = true;
        a.frame = Frame::expanded();
        a.transition = None;
        a.components = vec!["music".into(), "todos".into()];
        a.selected = "todos".into();
        a.panel = Some(activities::Panel { kind: 2, ..Default::default() });
        a.switching = true;
        a.slide.set(a.layout.card.w);
        let card = a.layout.card;
        let footer = if a.a1_panel_shell() {
            layout::a1_todo_footer(card.w, card.h)
        } else {
            layout::todo_footer(card.w, card.h)
        };
        let footer_point = (
            card.x + footer.x + footer.w * 0.5,
            card.y + footer.y + footer.h * 0.5,
        );
        let close = if a.a1_panel_shell() {
            layout::a1_close(card.w)
        } else {
            layout::activity_close(card.w)
        };
        let close_point = (
            card.x + close.x + close.w * 0.5,
            card.y + close.y + close.h * 0.5,
        );
        // At the start of the slide, at the reviewer's ~100 ms / 151 DIP sample,
        // and one DIP before settle, the card owns the pointer but exposes no
        // action at its settled coordinates.
        for slide in [card.w, 151., 1.] {
            a.slide.set(slide);
            assert_eq!(a.hit(footer_point.0, footer_point.1), 0, "footer at {slide}");
            assert_eq!(a.hit(close_point.0, close_point.1), 0, "close at {slide}");
        }
        a.slide.set(0.);
        a.switching = false;
        assert_eq!(a.hit(footer_point.0, footer_point.1), 7);
        assert_eq!(a.hit(close_point.0, close_point.1), layout::ACTIVITY_CLOSE);
    }

    #[test]
    fn reverse_and_different_height_switches_keep_the_same_gate() {
        let mut a = app();
        a.opacity = 1.;
        a.expanded = true;
        a.frame = Frame::expanded();
        a.transition = None;
        a.components = vec!["music".into(), "todos".into()];
        a.selected = "music".into();
        a.cursor_inside = true;
        a.music_controls.snap(1.);
        // Reverse direction, and a shorter card than the outgoing todo card.
        a.layout.card.h = lyric_core::music_layout::music_height(0., 12.5) - 24.;
        a.switching = true;
        a.slide.set(-a.layout.card.w);
        let g = a.music_geometry();
        let progress = (
            a.layout.card.x + g.progress_hit.x + g.progress_hit.w * 0.5,
            a.layout.card.y + g.progress_hit.y + g.progress_hit.h * 0.5,
        );
        for slide in [-a.layout.card.w, -151., -1.] {
            a.slide.set(slide);
            assert_eq!(a.hit(progress.0, progress.1), 0, "progress at {slide}");
        }
        a.layout.card.h = lyric_core::music_layout::music_height(0., 12.5);
        a.slide.set(0.);
        a.switching = false;
        let g = a.music_geometry();
        let progress = (
            a.layout.card.x + g.progress_hit.x + g.progress_hit.w * 0.5,
            a.layout.card.y + g.progress_hit.y + g.progress_hit.h * 0.5,
        );
        assert_eq!(a.hit(progress.0, progress.1), 10);
    }

    #[test]
    fn reveal_gates_seek_and_volume_but_the_settled_card_routes_both() {
        let mut a = app();
        a.opacity = 1.;
        a.expanded = true;
        a.frame = Frame::expanded();
        a.transition = None;
        a.cursor_inside = true;
        a.music_controls.snap(1.);
        a.volume.level = Some(50);
        let g = a.music_geometry();
        let at = |r: Rect| {
            (
                a.layout.card.x + r.x + r.w * 0.5,
                a.layout.card.y + r.y + r.h * 0.5,
            )
        };
        let progress = at(g.progress_hit);
        let volume = at(g.volume_hit);
        assert_ne!(a.hit(volume.0, volume.1), volume::RAIL);
        a.hover = volume::BUTTON;
        assert_eq!(a.hit(progress.0, progress.1), 10);
        assert_eq!(a.hit(volume.0, volume.1), volume::RAIL);
        a.frame.card_reveal = 0.995;
        a.frame.content_opacity = 0.8;
        assert_eq!(a.hit(progress.0, progress.1), 0, "seek before content arrives");
        assert_eq!(a.hit(volume.0, volume.1), 0, "volume before content arrives");
        a.frame = Frame::expanded();
        // A real press-capture-release cycle only starts from the settled hit.
        let pressed = a.hit(volume.0, volume.1);
        assert_eq!(pressed, volume::RAIL);
        a.pressed = pressed;
        assert!(a.begin_volume_drag(volume.0));
        a.update_volume_drag(volume.0);
        assert!(a.finish_volume_drag());
        assert_eq!(a.pressed, volume::RAIL);
    }

    #[test]
    fn captured_swipe_keeps_card_actions_gated_until_release() {
        let mut a = app();
        a.hover = volume::BUTTON;
        a.volume.level = Some(50);
        a.opacity = 1.;
        a.expanded = true;
        a.frame = Frame::expanded();
        a.transition = None;
        a.cursor_inside = true;
        a.music_controls.snap(1.);
        let g = a.music_geometry();
        let progress = (
            a.layout.card.x + g.progress_hit.x + g.progress_hit.w * 0.5,
            a.layout.card.y + g.progress_hit.y + g.progress_hit.h * 0.5,
        );
        let volume = (
            a.layout.card.x + g.volume_hit.x + g.volume_hit.w * 0.5,
            a.layout.card.y + g.volume_hit.y + g.volume_hit.h * 0.5,
        );
        assert_eq!(a.hit(progress.0, progress.1), 10);
        assert_eq!(a.hit(volume.0, volume.1), volume::RAIL);
        let mut swipe = activities::Swipe::new(180., 80.);
        swipe.update(80., 80.);
        assert!(swipe.active);
        a.swipe = Some(swipe);
        assert_eq!(a.hit(progress.0, progress.1), 0, "seek during captured swipe");
        assert_eq!(a.hit(volume.0, volume.1), 0, "volume during captured swipe");
        a.swipe = None;
        assert_eq!(a.hit(progress.0, progress.1), 10);
        assert_eq!(a.hit(volume.0, volume.1), volume::RAIL);
    }


    #[test]
    fn volume_popup_tracks_custom_speaker_and_releases_seek_on_leave() {
        let mut island = app();
        island.expanded = true;
        island.opacity = 1.;
        island.frame = Frame::expanded();
        island.transition = None;
        island.music_custom.enabled = true;
        island.volume.level = Some(68);
        let geometry = island.music_geometry();
        let speaker = geometry.buttons.iter().find(|(id, _)| *id == volume::BUTTON).unwrap().1;
        let horizontal = island.layout.card.x + speaker.x + speaker.w * 0.5;
        let vertical = island.layout.card.y + speaker.y + speaker.h * 0.5;
        island.hover = island.hit(horizontal, vertical);
        assert_eq!(island.hover, volume::BUTTON);
        for offset in 1..=37 {
            island.hover = island.hit(horizontal, vertical - offset as f64);
            assert!(matches!(island.hover, volume::BUTTON | volume::RAIL));
        }
        let track = geometry.track;
        let target = (island.layout.card.x + track.x + track.w - 10., island.layout.card.y + track.y + 2.);
        assert_eq!(island.hit(target.0, target.1), volume::RAIL);
        island.hover = 0;
        assert_eq!(island.hit(target.0, target.1), 10);
    }

    #[test]
    fn volume_rail_is_a_bounded_demo_drag_and_never_touches_system_audio() {
        let mut a = app();
        a.opacity = 1.;
        a.expanded = true;
        a.frame = Frame::expanded();
        a.transition = None;
        a.rebuild_layout();
        a.volume.level = Some(78);
        a.hover = volume::BUTTON;
        let rail = a.music_geometry().volume_rail;
        let shape = a.shape().0;
        let at = |f: f64| shape.x + rail.x + rail.w * f;
        assert_eq!(a.hit(at(0.5), shape.y + rail.y + 1.), volume::RAIL);
        assert!(a.begin_volume_drag(at(0.25)));
        assert_eq!(a.volume.level, Some(25));
        a.update_volume_drag(at(0.80));
        assert_eq!(a.volume.level, Some(80));
        assert!(a.finish_volume_drag());
        assert!(!a.volume_dragging);
        // No endpoint means no invented preview level and no drag: the rail simply
        // does nothing until the default device becomes readable again.
        a.volume.level = None;
        assert!(!a.begin_volume_drag(at(0.60)));
        assert!(!a.volume_dragging);
        assert_eq!(a.volume.level, None);
    }
    #[test]
    fn pointer_crosses_the_magnetic_gap_within_leave_grace() {
        let mut a = app();
        a.opacity = 1.;
        a.expanded = true;
        a.frame = Frame::expanded();
        a.transition = None;
        a.cursor_inside = true;
        a.track_pointer_presence(false);
        assert!(a.leave_at.is_some(), "leaving the card starts the grace timer");
        a.track_pointer_presence(true);
        assert!(a.leave_at.is_none(), "entering the dock cancels the grace timer");
    }
    #[test]
    fn floating_host_is_clamped_above_short_work_areas() {
        assert_eq!(floating_host_y(0, 300, 0.95, 264, 1.0), 36);
        assert_eq!(floating_host_y(100, 500, 0.0, 264, 1.0), 100);
        assert_eq!(floating_host_y(0, 400, 0.5, 264, 1.0), 136);
    }
    #[test]
    fn liquid_drag_targets_elastic_offsets_without_moving_the_window() {
        let mut a = app();
        a.settings["Floating"] = json!(false);
        a.begin_float_drag();
        assert_eq!(a.drag_scale_x.target, lyric_core::shared_motion::DRAG_PRESS_SCALE);
        a.update_float_drag(240., 80.);
        let (ox, oy, sx, sy) = lyric_core::shared_motion::elastic_drag(240., 80.);
        assert_eq!(a.drag_offset_x.target, ox);
        assert_eq!(a.drag_offset_y.target, oy);
        assert_eq!(a.drag_scale_x.target, sx);
        assert_eq!(a.drag_scale_y.target, sy);
        // 拖拽从不移动窗口、也从不需要 Floating 开关。
        assert!(a.dragging.is_none());
        assert_eq!(a.settings["Floating"], json!(false));
        a.finish_float_drag();
        assert_eq!(a.drag_offset_x.target, 0.);
        assert_eq!(a.drag_offset_y.target, 0.);
        assert_eq!(a.drag_scale_x.target, 1.);
        assert!(a.dragging.is_none());
    }
    #[test]
    fn swipes_work_on_both_views_but_leave_controls_alone() {
        let mut a = app();
        a.timers.create(&json!({"mode":"stopwatch"})).unwrap();
        a.refresh_components();
        a.settings["SwipeActivities"] = json!(false);
        assert!(!a.can_swipe(0));
        a.settings["SwipeActivities"] = json!(true);
        for expanded in [false, true] {
            a.expanded = expanded;
            for hit in [0, 1, 13, 40, 41, 42] {
                assert!(a.can_swipe(hit));
            }
            for hit in [-1, 2, 3, 4, 5, 6, 7, 10, 30, 31] {
                assert!(!a.can_swipe(hit));
            }
        }
    }
    #[test]
    fn releasing_a_swipe_keeps_the_rendered_position_continuous() {
        for expanded in [false, true] {
            let mut a = app();
            let id = a.timers.create(&json!({"mode":"stopwatch"})).unwrap();
            a.refresh_components();
            a.expanded = expanded;
            let width = if expanded {
                a.layout.card.w
            } else {
                a.layout.capsule.w
            };
            let mut swipe = activities::Swipe::new(100., 80.);
            swipe.update(30., 80.);
            let offset = swipe.dx;
            assert!(a.finish_swipe(swipe));
            // 原版多卡切换：展开与收起态都轮换到相邻模块，并保持滑动位移连续。
            assert_eq!(a.selected, format!("timer:{id}"));
            assert!((a.slide.value - width - offset).abs() < 0.001);
            assert!(a.slide_outgoing);
        }
    }
    #[test]
    fn repeated_swipes_advance_through_every_expanded_component_in_stable_order() {
        let mut a = app();
        a.timers.create(&json!({"mode":"stopwatch"})).unwrap();
        a.refresh_components();
        a.expanded = true;
        let order = a.components.clone();
        assert!(order.len() >= 2);
        let start = order.iter().position(|c| c == &a.selected).unwrap();
        // 同一方向连续滑动必须按稳定顺序逐张前进，而不是在两张卡之间往返。
        for step in 1..=order.len() {
            let mut swipe = activities::Swipe::new(100., 80.);
            swipe.update(30., 80.);
            assert!(a.finish_swipe(swipe));
            assert_eq!(a.selected, order[(start + step) % order.len()]);
            assert_eq!(a.components, order);
        }
    }
    #[test]
    fn short_swipe_returns_without_changing_the_component() {
        let mut a = app();
        a.timers.create(&json!({"mode":"stopwatch"})).unwrap();
        a.refresh_components();
        let mut swipe = activities::Swipe::new(100., 80.);
        swipe.update(120., 80.);
        assert!(a.finish_swipe(swipe));
        assert_eq!(a.selected, "music");
        assert_eq!(a.slide.value, 20.);
        assert!(!a.slide_outgoing);
    }
    #[test]
    fn disabled_body_click_does_not_expand_but_cover_does() {
        unsafe {
            let mut a = app();
            a.settings["ClickAnywhereExpand"] = json!(false);
            let c = a.layout.capsule;
            assert_eq!(a.hit(c.x + 22., c.y + 20.), 1);
            assert_eq!(a.hit(c.x + 75., c.y + 20.), 0);
            a.activate(0);
            assert!(!a.expanded);
            a.activate(1);
            assert!(a.expanded && a.held);
        }
    }
    #[test]
    fn enabled_body_click_expands_without_changing_playback() {
        unsafe {
            let mut a = app();
            a.settings["ClickAnywhereExpand"] = json!(true);
            let before = a.snapshot["isPlaying"].clone();
            a.activate(0);
            assert!(a.expanded && a.held);
            assert_eq!(a.snapshot["isPlaying"], before);
            a.settings["MusicExpandedLayout"] = json!("SideBySide");
            a.music_mix = 0.;
            a.frame = Frame::expanded();
            a.transition = None;
            let c = a.layout.card;
            let g = a.music_geometry();
            let button = g.buttons[3].1;
            assert_eq!(
                a.hit(
                    c.x + button.x + button.w / 2.,
                    c.y + button.y + button.h / 2.
                ),
                4
            );
            a.activate(4);
            assert!(a.expanded);
            assert_eq!(a.snapshot["isPlaying"], false);
        }
    }
    #[test]
    fn body_click_option_is_boolean_and_preserves_other_settings() {
        let original = config::defaults();
        assert_eq!(original["PauseNotifications"], false);
        assert!(original.get("FollowWindowsDnd").is_none());
        assert_eq!(original["ClickAnywhereExpand"], true);
        assert_eq!(original["CoverBackground"], false);
        assert_eq!(original["OnlineSongInfo"], true);
        let updated = config::validate_setting(
            json!({"key":"ClickAnywhereExpand","value":true,"settings":original}),
        )
        .unwrap();
        assert_eq!(updated["ClickAnywhereExpand"], true);
        assert_eq!(updated["Motion"], original["Motion"]);
        assert!(config::validate_setting(
            json!({"key":"ClickAnywhereExpand","value":"true","settings":original})
        )
        .is_err());
    }
    /// Mouse and keyboard reconnect several times a day on their own — a wireless mouse waking up,
    /// a KVM switching — so they are the two device reminders that turn into noise. Off by default,
    /// carried over once for installs that inherited 2.0.0's bundle default.
    #[test]
    fn mouse_and_keyboard_reminders_default_off() {
        let s = config::defaults();
        for key in [
            "MouseConnectionRemindersEnabled",
            "KeyboardConnectionRemindersEnabled",
        ] {
            assert_eq!(s[key], json!(false), "{key}");
            // Still a real switch: turning it on must validate and stick.
            assert_eq!(
                config::validate_setting(json!({"key":key,"value":true,"settings":s.clone()}))
                    .unwrap()[key],
                json!(true),
                "{key}"
            );
            assert!(
                config::validate_setting(json!({"key":key,"value":1,"settings":s.clone()}))
                    .is_err(),
                "{key}"
            );
        }
        // Everything else in the device bundle keeps its 2.0.0 default.
        for key in [
            "HeadphoneConnectionRemindersEnabled",
            "SpeakerConnectionRemindersEnabled",
            "GamepadConnectionRemindersEnabled",
            "DeviceDisconnectRemindersEnabled",
        ] {
            assert_eq!(s[key], json!(true), "{key}");
        }
        // A 2.0.0 install persisted `true` for both without anyone choosing it.
        let legacy = std::env::temp_dir().join(format!(
            "dotisle-device-defaults-{}.json",
            std::process::id()
        ));
        std::fs::write(&legacy,r#"{"DefaultsOnboardingVersion":1,"MouseConnectionRemindersEnabled":true,"KeyboardConnectionRemindersEnabled":true}"#).unwrap();
        let migrated = config::load(&legacy);
        assert_eq!(migrated["DeviceDefaultsVersion"], json!(1));
        assert_eq!(migrated["MouseConnectionRemindersEnabled"], json!(false));
        assert_eq!(migrated["KeyboardConnectionRemindersEnabled"], json!(false));
        // Once the marker is stamped, a user who turns them back on keeps that choice.
        std::fs::write(&legacy,r#"{"DefaultsOnboardingVersion":1,"DeviceDefaultsVersion":1,"MouseConnectionRemindersEnabled":true,"KeyboardConnectionRemindersEnabled":true}"#).unwrap();
        let chosen = config::load(&legacy);
        assert_eq!(chosen["MouseConnectionRemindersEnabled"], json!(true));
        assert_eq!(chosen["KeyboardConnectionRemindersEnabled"], json!(true));
        let _ = std::fs::remove_file(&legacy);
    }
    #[test]
    fn swipe_notifications_and_devices_default_on() {
        let s = config::defaults();
        for key in [
            "SwipeActivities",
            "NotificationsEnabled",
            "NotificationClickOpenApp",
            "DeviceRemindersEnabled",
        ] {
            assert_eq!(s[key], json!(true), "{key}");
            assert!(
                config::validate_setting(json!({"key":key,"value":"yes","settings":s.clone()}))
                    .is_err(),
                "{key}"
            );
            assert_eq!(
                config::validate_setting(json!({"key":key,"value":false,"settings":s.clone()}))
                    .unwrap()[key],
                json!(false),
                "{key}"
            );
        }
        // A settings.json written by an older build has none of these keys, so the shipped
        // defaults — not the JSON — decide what a first run does.
        let loaded = config::load(std::path::Path::new(
            "no-such-settings-from-an-older-build.json",
        ));
        assert_eq!(loaded["SwipeActivities"], json!(true));
        assert_eq!(loaded["NotificationsEnabled"], json!(true));
        assert_eq!(loaded["DeviceRemindersEnabled"], json!(true));
        // A 1.4 install persisted `false` for all three and knows nothing about the marker, so the
        // one-time migration switches them on and records that it ran.
        let legacy = std::env::temp_dir().join(format!(
            "dotisle-defaults-migration-{}.json",
            std::process::id()
        ));
        std::fs::write(&legacy,r#"{"SwipeActivities":false,"NotificationsEnabled":false,"DeviceRemindersEnabled":false}"#).unwrap();
        let migrated = config::load(&legacy);
        assert_eq!(migrated["DefaultsOnboardingVersion"], json!(1));
        for key in [
            "SwipeActivities",
            "NotificationsEnabled",
            "DeviceRemindersEnabled",
        ] {
            assert_eq!(migrated[key], json!(true), "{key}");
        }
        // Once the marker is stamped those same false values are a real opt-out and must survive.
        std::fs::write(&legacy,r#"{"DefaultsOnboardingVersion":1,"SwipeActivities":false,"NotificationsEnabled":false,"DeviceRemindersEnabled":false}"#).unwrap();
        let opted_out = config::load(&legacy);
        for key in [
            "SwipeActivities",
            "NotificationsEnabled",
            "DeviceRemindersEnabled",
        ] {
            assert_eq!(opted_out[key], json!(false), "{key}");
        }
        let _ = std::fs::remove_file(&legacy);
        assert!(notifications::Policy::from_settings(&json!({})).enabled);
        // Nothing opted in, so a first-run island already swipes between components.
        let mut a = app();
        a.timers.create(&json!({"mode":"stopwatch"})).unwrap();
        a.refresh_components();
        assert_eq!(a.components.len(), 2);
        assert!(a.can_swipe(0));
        assert!(a.can_swipe(41));
        assert!(!a.can_swipe(2));
    }
}

#[cfg(test)]
mod v121_tests {
    use super::*;
    #[test]
    fn independent_click_defaults_and_retired_options() {
        let s = config::defaults();
        assert_eq!(s["NotificationClickOpenApp"], true);
        assert_eq!(s["MusicClickOpenApp"], false);
        for key in ["NotificationCompatibility", "CardMaterial"] {
            assert!(s.get(key).is_none());
            assert!(
                config::validate_setting(json!({"key":key,"value":true,"settings":s})).is_err()
            );
        }
        let s =
            config::validate_setting(json!({"key":"MusicClickOpenApp","value":true,"settings":s}))
                .unwrap();
        assert_eq!(s["NotificationClickOpenApp"], true);
        assert_eq!(s["MusicClickOpenApp"], true);
    }
    #[test]
    fn preview_and_close_do_not_launch_app() {
        let mut app = App::new(PathBuf::new(), PathBuf::new(), true);
        app.notification_preview = true;
        app.banner.notice = Some(notifications::Notice {
            app_id: "".into(),
            ..Default::default()
        });
        unsafe { app.activate(12) }
        assert!(app.error.is_none());
        app.notification_preview = false;
        unsafe { app.activate(11) }
        assert!(app.error.is_none());
        unsafe { app.activate(12) }
        assert!(app.error.is_some());
        app.error = None;
        app.settings["NotificationClickOpenApp"] = json!(false);
        unsafe { app.activate(12) }
        assert!(app.error.is_none());
    }
}

#[cfg(test)]
mod music_jump_tests {
    use super::*;
    #[test]
    fn music_title_and_cover_follow_independent_switch() {
        unsafe {
            let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
            a.opacity = 1.;
            a.expanded = true;
            a.frame = Frame::expanded();
            a.transition = None;
            let c = a.layout.card;
            let g = a.music_geometry();
            let inside = |r: Rect| (c.x + r.x + r.w * 0.5, c.y + r.y + r.h * 0.5);
            let (tx, ty) = inside(g.title);
            let (cx, cy) = inside(g.cover);
            assert_eq!(a.hit(tx, ty), 0);
            a.settings["MusicClickOpenApp"] = json!(true);
            assert_eq!(a.hit(tx, ty), 13);
            assert_eq!(a.hit(cx, cy), 1);
            let expanded = a.expanded;
            a.activate(13);
            assert_eq!(a.expanded, expanded);
            assert!(a.error.is_some());
            let before = a.snapshot["isPlaying"].clone();
            a.activate(4);
            assert_ne!(a.snapshot["isPlaying"], before);
        }
    }

    #[test]
    fn console_tabs_change_the_card_without_controlling_playback() {
        use lyric_core::music_layout::{music_console_tabs, MUSIC_CONSOLE_TAB, MUSIC_LYRICS_TAB};
        let mut app = App::new(PathBuf::new(), PathBuf::new(), true);
        assert_eq!(app.settings["MusicExpandedLayout"], "Console");
        app.opacity = 1.;
        app.expanded = true;
        app.frame = Frame::expanded();
        // 5.5.5 起设置只暴露光屿画廊（SideBySide，position 0），Console 物理不可达；
        // 保留旧的控台/歌词切换实现作为历史几何分支，这里直接驱动其 mix 以继续覆盖。
        app.music_mix = -1.;
        let card = app.layout.card;
        let [console, lyrics] = music_console_tabs(card.w);
        let probe = |app: &App, r: Rect| app.hit(card.x + r.x + r.w / 2., card.y + r.y + r.h / 2.);
        let before = app.snapshot.clone();
        assert_eq!(probe(&app, lyrics), MUSIC_LYRICS_TAB);
        unsafe { app.activate(MUSIC_LYRICS_TAB); }
        assert_eq!(app.music_geometry().cover.w, 0.);
        assert_eq!(probe(&app, console), MUSIC_CONSOLE_TAB);
        unsafe { app.activate(MUSIC_CONSOLE_TAB); }
        assert!(app.music_geometry().cover.w > 0.);
        assert_eq!(app.snapshot, before);
    }
}

#[cfg(test)]
mod v13_tests {
    use super::*;
    fn app() -> App {
        App::new(PathBuf::new(), PathBuf::new(), true)
    }
    fn reminder(id: &str) -> todos::Todo {
        todos::Todo {
            color: "#F3D79B".into(),
            id: id.into(),
            title: format!("待办 {id}"),
            content: String::new(),
            date: "2026-10-16".into(),
            time: "09:00".into(),
            daily: false,
            completed: false,
            completed_date: None,
            last_reminded_date: None,
            snooze_until: None,
        }
    }
    fn notice(title: &str) -> Queued {
        Queued {
            notice: notifications::Notice {
                title: title.into(),
                ..Default::default()
            },
            todo: None,
            chime: true,
        }
    }
    /// The capsule may shrink for a short lyric, but the window and the expanded
    /// card must stay exactly where they were.
    #[test]
    fn collapsed_capsule_resizes_without_moving_host_or_card() {
        let mut a = app();
        let base = a.compact_base();
        a.layout.reserve_compact(base);
        let (host, card, card_x) = (a.layout.host.w, a.layout.card.w, a.layout.card.x);
        a.layout.set_compact(140., 40.);
        assert_eq!(a.layout.capsule.w, 140.);
        assert_eq!(a.layout.host.w, host);
        assert_eq!(a.layout.card.w, card);
        a.layout.set_compact(base, 48.);
        assert_eq!(a.layout.capsule.w, base);
        assert_eq!(a.layout.host.w, host);
        assert_eq!(a.layout.card.w, card);
        assert_eq!(a.layout.card.x, card_x);
    }
    /// Auto width off is the 1.2 behaviour: the capsule is exactly the stored width.
    #[test]
    fn auto_width_off_keeps_the_stored_capsule_width() {
        let mut a = app();
        unsafe {
            a.settings["CompactWidth"] = json!(300.);
            a.settings["AutoCompactWidth"] = json!(false);
            a.compact_size = compact::Resize::new(300., 40.);
            a.update_compact_layout().unwrap();
            assert_eq!(a.layout.capsule.w, 300.);
            assert_eq!(a.compact_size.width_target, 300.);
            a.settings["AutoCompactWidth"] = json!(true);
            a.update_compact_layout().unwrap();
            assert!(a.compact_size.width_target < 300. && a.compact_size.width_target >= 140.);
        }
    }
    #[test]
    fn lyric_cover_color_is_independent_of_both_surface_switches() {
        let a = app();
        let palette = crate::cover_color::CoverPalette {
            background: 0x382020,
            accent: 0xf9b5a2,
        };
        for mini in [false, true] {
            for island in [false, true] {
                for card in [false, true] {
                    for lyric in [false, true] {
                        for cover in [None, Some(palette)] {
                            let mut s = a.scene();
                            s.material = renderer::Material::SmokedCrystal;
                            s.classic_capsule = renderer::Material::SmokedCrystal;
                            s.mini_capsule = renderer::Material::SmokedCrystal;
                            s.mini = mini;
                            s.cover_background = island;
                            s.expanded_cover_background = card;
                            s.lyric_cover_color = lyric;
                            s.progress_color = 0xffa9e6cd;
                            s.component_color = 0xffb1e8d1;
                            let (expanded, compact) = renderer::cover_scenes(&s, cover);
                            let expected = if lyric && cover.is_some() {
                                0xfff9b5a2
                            } else {
                                s.progress_color
                            };
                            assert_eq!(expanded.progress_color, expected);
                            assert_eq!(compact.progress_color, expected);
                            assert_eq!(
                                expanded.component_color,
                                if card && cover.is_some() {
                                    0xfff9b5a2
                                } else {
                                    s.component_color
                                }
                            );
                            assert_eq!(
                                compact.component_color,
                                if island && cover.is_some() {
                                    0xfff9b5a2
                                } else {
                                    s.component_color
                                }
                            );
                        }
                    }
                }
            }
        }
    }
    #[test]
    fn album_color_source_produces_distinct_cover_accents_across_materials() {
        let mut a = app();
        a.settings["IslandColorSource"] = json!("Content");
        a.settings["ExpandedMonetEnabled"] = json!(true);
        a.settings["LyricColorFromCover"] = json!(true);
        let make_png = |rgb: [u8; 3]| -> Vec<u8> {
            let mut img = image::RgbaImage::new(24, 24);
            for px in img.pixels_mut() {
                *px = image::Rgba([rgb[0], rgb[1], rgb[2], 255]);
            }
            let mut buf = Vec::new();
            img.write_to(&mut std::io::Cursor::new(&mut buf), image::ImageFormat::Png).unwrap();
            buf
        };
        let red_seed = Renderer::prepare_cover(Some(&make_png([220, 42, 42]))).unwrap().unwrap().seed.unwrap();
        let blue_seed = Renderer::prepare_cover(Some(&make_png([36, 98, 224]))).unwrap().unwrap().seed.unwrap();
        let red_roles = dotisle_domain::dynamic_color::roles(red_seed, true, true, false);
        let blue_roles = dotisle_domain::dynamic_color::roles(blue_seed, true, true, false);
        for mat in [renderer::Material::LightField, renderer::Material::SmokedCrystal, renderer::Material::AcrylicClassic] {
            let mut s = a.scene();
            s.material = mat;
            let (exp_r, _) = renderer::cover_scenes(&s, Some(crate::cover_color::CoverPalette { background: red_roles.surface_container_high, accent: red_roles.primary }));
            let (exp_b, _) = renderer::cover_scenes(&s, Some(crate::cover_color::CoverPalette { background: blue_roles.surface_container_high, accent: blue_roles.primary }));
            assert_ne!(exp_r.progress_color, exp_b.progress_color);
            assert_ne!(exp_r.component_color, exp_b.component_color);
            assert!(((exp_r.progress_color >> 16) & 255) > (exp_r.progress_color & 255));
            assert!((exp_b.progress_color & 255) > ((exp_b.progress_color >> 16) & 255));
        }
        assert_eq!(a.scene().popup_material, renderer::Material::SmokedCrystal);
    }
    #[test]
    fn compact_second_line_requires_a_translation_and_ignores_next_line() {
        let mut a = app();
        a.snapshot["frame"] = json!({"currentLine":"You are my sunshine","currentTranslation":"你是我的阳光","nextLine":"下一句"});
        a.settings["CompactTranslation"] = json!(true);
        a.settings["ChineseTwoLine"] = json!(false);
        assert_eq!(a.compact_secondary_for(), "你是我的阳光");
        a.settings["IslandSizeMode"] = json!("Mini");
        assert_eq!(a.compact_secondary_for(), "");
        assert_eq!(lyric_presentation::translation(&a.snapshot, true), "你是我的阳光");
        a.settings["IslandSizeMode"] = json!("Classic");
        a.settings["CompactTranslation"] = json!(false);
        assert_eq!(a.compact_secondary_for(), "");
        a.settings["ChineseTwoLine"] = json!(true);
        assert_eq!(a.compact_secondary_for(), "");
        a.snapshot["frame"] =
            json!({"currentLine":"晚风轻轻","currentTranslation":"","nextLine":"音乐刚好"});
        assert_eq!(a.compact_secondary_for(), "");
        a.settings["CompactTranslation"] = json!(true);
        assert_eq!(a.compact_secondary_for(), "");
    }
    /// A burst of notifications must not overwrite each other, and a pending
    /// reminder must never be evicted to make room for one.
    #[test]
    fn notifications_queue_and_reminders_are_never_evicted() {
        let mut a = app();
        for i in 0..9 {
            a.enqueue(notice(&format!("n{i}")));
        }
        assert_eq!(a.queue.len(), 8);
        assert_eq!(a.queue.front().unwrap().notice.title, "n1");
        a.enqueue_todo(&reminder("t1"));
        assert_eq!(a.queue.len(), 9);
        assert!(a.queue.iter().any(|e| e.todo.as_deref() == Some("t1")));
        for i in 0..40 {
            a.enqueue(notice(&format!("m{i}")));
        }
        assert!(a.queue.iter().any(|e| e.todo.as_deref() == Some("t1")));
    }
    #[test]
    fn completing_or_deleting_a_todo_cancels_its_pending_banner() {
        let mut a = app();
        a.enqueue_todo(&reminder("t1"));
        a.enqueue_todo(&reminder("t2"));
        a.cancel_todo("t1");
        assert_eq!(a.queue.len(), 1);
        assert_eq!(a.queue[0].todo.as_deref(), Some("t2"));
    }
    #[test]
    fn state_exposes_todos_version_and_pending_page() {
        let mut a = app();
        a.pending_page = Some("todos".into());
        a.pending_request=2;
        a.pending_center_action=json!({"action":"todoEdit","id":"t1"});
        unsafe {
            a.request(json!({"version":1,"command":"pageSeen","value":{"requestId":1}}));
            assert_eq!(a.pending_page.as_deref(),Some("todos"));
            assert_eq!(a.pending_center_action["id"],"t1");
            let state = a.request(json!({"version":1,"command":"state"}));
            assert_eq!(state["version"], DISPLAY_VERSION);
            assert!(state["todos"].is_array());
            assert!(state["today"]
                .as_str()
                .is_some_and(|d| todos::valid_date(d)));
            assert_eq!(state["pendingPage"], "todos");
            assert_eq!(
                a.request(json!({"version":1,"command":"pageSeen"}))["success"],
                true
            );
            assert!(a.pending_page.is_none());
        }
    }
    /// Demo runs are self-checks: they must never create or edit a todo file.
    #[test]
    fn demo_mode_leaves_the_todo_store_untouched() {
        let mut a = app();
        unsafe {
            let saved=a.request(json!({"version":1,"command":"todoSave","value":{"title":"x","date":"2026-10-16","time":"09:00"}}));
            assert_eq!(saved["success"], true);
            assert!(a.todos.items.is_empty());
            assert_eq!(a.request(json!({"version":1,"command":"todoComplete","value":{"id":"x","completed":true}}))["success"],true);
            assert_eq!(
                a.request(json!({"version":1,"command":"todoDelete","value":{"id":"x"}}))
                    ["success"],
                true
            );
            assert!(a.todos.items.is_empty());
        }
    }
    /// Un-completing a reminder must not replay it: the delivery marker for that
    /// date survives, so a finished item never chimes twice.
    #[test]
    fn uncompleting_a_reminder_does_not_replay_it() {
        let p = std::env::temp_dir().join(format!(
            "LyricIsland.UncompleteTest.{}.{}.json",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        let mut store = todos::Store::new(p.clone());
        let now = todos::Now {
            date: "2026-10-16".into(),
            time: "09:00".into(),
        };
        let id = store
            .save(&json!({"title":"喝水","date":"2026-10-16","time":"09:00"}))
            .unwrap();
        assert_eq!(store.poll(&now).unwrap().len(), 1);
        store.complete(&id, false, &now).unwrap();
        assert!(store.poll(&now).unwrap().is_empty());
        let _ = std::fs::remove_file(p);
    }
    #[test]
    fn delivered_reminders_land_in_history_and_the_switch_silences_it() {
        let mut a = app();
        a.enqueue_todo(&reminder("t1"));
        assert_eq!(a.history.items.len(), 1);
        assert_eq!(a.history.items[0].kind, "todo");
        assert_eq!(a.history.items[0].todo_id.as_deref(), Some("t1"));
        assert_eq!(a.history.list()[0]["title"], "待办 t1");
        a.settings["NotificationHistoryEnabled"] = json!(false);
        a.enqueue_todo(&reminder("t2"));
        assert_eq!(a.history.items.len(), 1);
    }
    #[test]
    fn history_clear_rejects_unknown_kinds_and_can_target_one() {
        let mut a = app();
        a.enqueue_todo(&reminder("t1"));
        unsafe {
            assert_eq!(
                a.request(json!({"version":1,"command":"historyClear","value":{"kind":"bogus"}}))
                    ["success"],
                false
            );
            assert_eq!(
                a.request(json!({"version":1,"command":"historyClear"}))["success"],
                true
            );
        }
        assert!(a.history.items.is_empty());
    }
    #[test]
    fn island_presence_follows_need_not_switches() {
        assert!(island_needed(
            true, true, true, false, false, false, false, false
        ));
        assert!(island_needed(
            true, false, false, false, false, false, false, false
        ));
        assert!(!island_needed(
            true, false, true, false, false, false, false, false
        ));
        assert!(island_needed(
            false, false, true, true, false, false, false, false
        ));
        assert!(island_needed(
            false, false, true, false, false, true, false, false
        ));
        assert!(island_needed(
            false, false, true, false, true, false, false, false
        ));
        assert!(island_needed(
            false, false, true, false, false, false, true, false
        ));
        assert!(island_needed(
            false, false, true, false, false, false, false, true
        ));
        assert!(!island_needed(
            false, false, true, false, false, false, false, false
        ));
    }
}

#[cfg(test)]
mod hide_gesture_tests {
    use super::*;
    #[test]
    fn an_upward_drag_is_neither_a_click_nor_a_horizontal_swipe() {
        let start = (100., 80.);
        assert!(within_click_slop(Some(start), 102., 78.));
        assert!(!within_click_slop(Some(start), 102., 46.));
        assert!(!within_click_slop(None, 100., 80.));
        let mut swipe = activities::Swipe::new(start.0, start.1);
        swipe.update(102., 46.);
        assert!(!swipe.active);
        swipe.update(64., 79.);
        assert!(swipe.active);
    }
    #[test]
    fn hide_is_available_with_one_component_and_preserves_timers() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        assert_eq!(a.settings["HiddenDisplay"], "Strip");
        let id = a.timers.create(&json!({"mode":"stopwatch"})).unwrap();
        a.hide_by_gesture();
        assert!(a.user_hidden);
        assert!(!a.held);
        assert!(a.timers.items.iter().any(|t| t.id == id && t.running));
    }
    #[test]
    fn hidden_display_switches_between_none_strip_and_mini() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.settings["HiddenDisplay"] = json!("None");
        a.hide_by_gesture();
        assert!(a.user_hidden && !a.hidden_edge() && !a.hidden_mini_mode() && !a.mini());
        a.settings["HiddenDisplay"] = json!("Strip");
        a.hide_by_gesture();
        assert!(a.user_hidden && a.hidden_edge() && !a.hidden_mini_mode() && !a.mini());
        a.settings["HiddenDisplay"] = json!("Mini");
        a.hide_by_gesture();
        assert!(a.user_hidden && !a.hidden_edge() && a.hidden_mini_mode() && a.mini());
        a.reveal_hidden_edge();
        assert!(!a.user_hidden && !a.hidden_mini_mode() && !a.mini());
    }
    #[test]
    fn practice_recover_step_shows_the_strip_and_finishes_on_click() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.settings["HiddenDisplay"] = json!("Strip");
        a.practice_request(&json!({"id":"practice-test","action":"start"}));
        while let Some(step) = a.practice_step() {
            if step == PracticeStep::Hide { break; }
            a.practice_event(step);
        }
        assert_eq!(a.practice_step(), Some(PracticeStep::Hide));
        assert!(!a.hidden_edge());
        a.hide_by_gesture();
        assert_eq!(a.practice_step(), Some(PracticeStep::Recover));
        assert!(a.user_hidden && a.hidden_edge());
        a.reveal_hidden_edge();
        assert!(!a.user_hidden && !a.hidden_edge());
        assert_eq!(a.practice_step(), None);
        a.practice_request(&json!({"id":"practice-test","action":"finish"}));
        assert!(a.practice.is_none());
    }
    #[test]
    fn practice_skips_swipe_when_only_one_component_exists() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.components.truncate(1);
        a.settings["SwipeActivities"] = json!(true);
        a.practice_request(&json!({"id":"practice-swipe","action":"start"}));
        let mut seen = Vec::new();
        while let Some(step) = a.practice_step() {
            seen.push(step);
            a.practice_event(step);
        }
        assert!(!seen.contains(&PracticeStep::Swipe), "{seen:?}");
        assert!(seen.contains(&PracticeStep::Hide) && seen.contains(&PracticeStep::Recover));
    }
    #[test]
    fn four_way_island_strip_and_mini_morphs_start_smoothly_and_interrupt_cleanly() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.opacity = 1.;
        a.settings["Animation"] = json!(true);

        // 1. 灵动岛 -> 蓝条：起跳几何必须为真实正常胶囊，绝不能提前退化为蓝条尺寸
        a.settings["HiddenDisplay"] = json!("Strip");
        a.hide_by_gesture();
        assert!(a.user_hidden && a.hidden_edge() && a.island_morph.active());
        assert_eq!(a.island_morph.mode(), morph_transition::IslandMode::Strip);
        let p_strip_start = a.island_morph.presentation(0., a.layout.host);
        assert!(p_strip_start.rect.w > 150. && p_strip_start.rect.h >= 38.);

        // 2. 中途立即点按蓝条 -> 还原灵动岛（连续不跳变，且绝不误展开卡片）
        let t_mid = a.start.elapsed().as_secs_f64();
        let before = a.island_morph.presentation(t_mid, a.layout.host);
        a.settings["ClickAnywhereExpand"] = json!(true);
        a.settings["HoverExpand"] = json!(true);
        a.reveal_hidden_edge();
        assert!(!a.user_hidden && !a.hidden_edge() && a.island_morph.active());
        assert_eq!(a.island_morph.mode(), morph_transition::IslandMode::Normal);
        assert!(!a.expanded && !a.held && a.transition.is_none() && a.suppress_hover_expand);
        a.track_pointer_presence(true);
        assert!(!a.expanded, "restoring from strip must never open expanded card");
        let after = a.island_morph.presentation(t_mid, a.layout.host);
        assert!((before.rect.w - after.rect.w).abs() < 2.0);

        // 3. 灵动岛展开态右键直缩 -> Mini 岛：起点高且未提前置为 Mini
        a.expanded = true;
        a.held = true;
        a.frame = Frame::expanded();
        a.settings["HiddenDisplay"] = json!("Mini");
        a.hide_by_gesture();
        assert!(!a.expanded && !a.held && a.hidden_mini_mode() && a.island_morph.active());
        assert_eq!(a.island_morph.mode(), morph_transition::IslandMode::Mini);

        // 4. Mini 岛还原 -> 灵动岛（不展开卡片，且内容全过程不归零）
        a.reveal_hidden_edge();
        assert!(!a.user_hidden && !a.hidden_mini_mode() && a.island_morph.active());
        assert!(!a.expanded && !a.held && a.transition.is_none());
        assert_eq!(a.island_morph.mode(), morph_transition::IslandMode::Normal);
    }

    #[test]
    fn hint_theme_carries_the_high_contrast_setting_into_every_popup_host() {
        let mut app = App::new(PathBuf::new(), PathBuf::new(), true);
        app.settings["PopupMaterial"] = json!("SmokedCrystal");
        app.settings["DynamicColorHighContrast"] = json!(false);
        let normal = app.hint_theme();
        assert_eq!(normal.material, renderer::Material::SmokedCrystal);
        assert!(!normal.high_contrast);
        let surface = crate::surface::Surface::expanded(normal.material, normal.cover_background)
            .with_high_contrast(normal.high_contrast);
        assert!(surface.popup_shell(), "normal SmokedCrystal keeps the A2 shell");

        app.settings["DynamicColorHighContrast"] = json!(true);
        let accessible = app.hint_theme();
        assert!(accessible.high_contrast, "hint_theme must carry the live setting");
        let surface = crate::surface::Surface::expanded(accessible.material, accessible.cover_background)
            .with_high_contrast(accessible.high_contrast);
        assert!(!surface.popup_shell(), "high contrast keeps the accessibility fallback");
    }

    #[test]
    fn reapplying_current_size_mode_preserves_island_interaction() {
        let mut app = App::new(PathBuf::new(), PathBuf::new(), true);
        app.opacity = 1.;
        app.settings["Animation"] = json!(true);
        app.settings["IslandSizeMode"] = json!("Classic");
        app.seeking = true;
        app.pressed = 1;
        let result = unsafe {
            app.request(json!({"version":1,"command":"update","value":{"key":"IslandSizeMode","value":"Classic"}}))
        };
        assert_eq!(result["success"], true, "{result}");
        assert!(app.seeking && app.pressed == 1);
        assert!(!app.island_morph.active());
    }

    #[test]
    fn size_mode_toggle_starts_from_previous_geometry_instead_of_target() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.opacity = 1.;
        a.settings["Animation"] = json!(true);
        a.settings["IslandSizeMode"] = json!("Classic");
        let result = unsafe {
            a.request(json!({"version":1,"command":"update","value":{"key":"IslandSizeMode","value":"Mini"}}))
        };
        assert_eq!(result["success"], true, "{result}");
        assert!(a.island_morph.active());
        assert_eq!(a.island_morph.mode(), morph_transition::IslandMode::Mini);
        let p0 = a.island_morph.presentation(0., a.layout.host);
        assert!(p0.rect.h >= 38. && p0.mini_mix < 0.05, "expected start from classic capsule, got {:?}", p0);
    }

    #[test]
    fn fullscreen_state_requests_share_the_heartbeat_snapshot() {
        let mut app = App::new(PathBuf::new(), PathBuf::new(), true);
        app.foreground_fullscreen = true;
        app.fullscreen_suppressed = true;
        let previous = Instant::now() - Duration::from_millis(200);
        app.last_poll = previous;
        app.poll_media(false);
        app.poll_media(true);
        assert_eq!(app.last_poll, previous);
        app.fullscreen_suppressed = false;
        app.poll_media(true);
        assert!(app.last_poll > previous);
        let latest = app.last_poll;
        app.poll_media(true);
        assert_eq!(app.last_poll, latest);
        app.foreground_fullscreen = false;
        app.poll_media(true);
        assert!(app.last_poll > latest);
    }

    #[test]
    fn fullscreen_retracts_only_wellness_even_if_it_was_already_queued_or_visible() {
        use reminder_plugins::Kind::{Stand, Water};
        let mut app = App::new(PathBuf::new(), PathBuf::new(), true);
        app.alerts.enqueue(capsule_alert::Alert::wellness(Stand));
        app.alerts.enqueue(capsule_alert::Alert::wellness(Water));
        let (base, radius) = app.shape();
        assert!(app.alerts.begin_at(base, radius, app.layout.host, base.y, 0., false, false));
        assert_eq!(app.alerts.active.as_ref().unwrap().key, Stand.alert_key());
        app.alerts.enqueue(capsule_alert::Alert::device("fixture", "Usb", "Device", true, None, false));
        app.suppress_wellness_interrupt();
        assert!(!app.alerts.has_wellness());
        assert!(!app.alerts.visible());
        assert!(app.alerts.pending(), "must not remove non-wellness alerts");
    }

    #[test]
    fn widget_extension_releases_owned_state_and_preserves_shared_sampling() {
        let mut app = App::new(PathBuf::new(), PathBuf::new(), true);
        assert_eq!(app.settings["WidgetSystemEnabled"], true);
        app.widgets.as_mut().unwrap().data.value = json!({"fixture":{"free":1}});
        app.shared_widget_data.value = json!({"island-weather":{"temperature":21},"focusStats":{"todayMs":900}});
        app.pending_page = Some("widgets".into());
        app.pending_center_action = json!({"action":"widgetConfigure","id":"fixture"});
        let call = |app: &mut App, command, value: Value| unsafe {
            app.request(json!({"version":1,"command":command,"value":value}))
        };
        assert_eq!(call(&mut app, "extensionSetEnabled", json!({"id":"widgets","enabled":false}))["success"], true);
        assert!(app.widgets.is_none());
        assert_eq!(app.pending_page.as_deref(), Some("overview"));
        assert_eq!(app.pending_center_action, Value::Null);
        for command in ["widgetAdd", "widgetUpdate", "widgetRemove", "widgetLaunch", "overviewWidgetSet", "overviewWidgetRemove"] {
            assert_eq!(call(&mut app, command, json!({}))["message"], "小组件系统已关闭");
        }
        assert_eq!(call(&mut app, "settings", json!({"page":"widgets"}))["success"], false);
        assert_eq!(app.shared_widget_data.value["island-weather"]["temperature"], 21);
        assert_eq!(app.shared_widget_data.value["focusStats"]["todayMs"], 900);
        assert_eq!(call(&mut app, "extensionSetEnabled", json!({"id":"widgets","enabled":true}))["success"], true);
        assert!(app.widgets.as_ref().unwrap().data.value["fixture"].is_null());
    }

    #[test]
    fn extension_switches_reuse_configuration_and_drop_live_state() {
        let mut app = App::new(PathBuf::new(), PathBuf::new(), true);
        let switch = |app: &mut App, id: &str, enabled| unsafe {
            app.request(json!({"version":1,"command":"extensionSetEnabled","value":{"id":id,"enabled":enabled}}))
        };
        assert!(app.ai_quota.is_none() && app.agent.is_none());
        assert_eq!(switch(&mut app, "quota", true)["success"], true);
        app.ai_quota = Some(Box::default());
        app.agent = Some(Box::default());
        app.alerts.enqueue(capsule_alert::Alert::verification("imap", "Mail", "123456".into()));
        app.alerts.enqueue(capsule_alert::Alert::verification("other", "Other", "234567".into()));
        app.alerts.enqueue(capsule_alert::Alert::quota("fixture", "Fixture", [Some(10.), None], [20, 10]));
        assert_eq!(switch(&mut app, "quota", false)["success"], true);
        assert!(app.ai_quota.is_none() && app.agent.is_none());
        assert_eq!(app.settings["AiQuotaMonitor"]["enabled"], false);
        assert_eq!(switch(&mut app, "mail", false)["success"], true);
        assert_eq!(app.settings["MailExtensionEnabled"], false);
        assert_eq!(app.settings["VerificationCodeEnabled"], true);
        let remaining = app.alerts.pop_next().unwrap();
        assert_eq!(remaining.code.as_deref(), Some("234567"));
        assert!(!app.alerts.pending());
        assert_eq!(switch(&mut app, "hydration", true)["reminderPlugins"]["hydration"]["minutes"], 60);
        assert_eq!(switch(&mut app, "sedentary", true)["reminderPlugins"]["sedentary"]["minutes"], 45);
        assert_eq!(switch(&mut app, "hydration", false)["reminderPlugins"]["sedentary"]["enabled"], true);
    }

    #[test]
    fn wellness_settings_and_suppression_gate_real_island_alerts() {
        use reminder_plugins::Kind::{Stand, Water};
        let mut app = App::new(PathBuf::new(), PathBuf::new(), true);
        app.settings["Animation"] = json!(false);
        let sample = |app: &mut App, active_ms| app.tick_reminder_plugins(screen_time::Sample {
            active_ms, continuous: true,
        }, false);
        let configure = |app: &mut App, value| {
            let result = unsafe { app.request(json!({"version":1,"command":"reminderPluginConfigure","value":value})) };
            assert_eq!(result["success"], true, "{result}");
        };
        for kind in [Stand, Water] { configure(&mut app, json!({"id":kind.id(),"minutes":1})); }
        sample(&mut app, 60_000);
        assert!(!app.alerts.pending(), "setting an interval alone must not enable reminders");
        for kind in [Stand, Water] { configure(&mut app, json!({"id":kind.id(),"enabled":true})); }
        for scenario in 0..4 {
            app.session_locked = scenario == 0;
            app.taskbar_suppressed = scenario == 1;
            app.fullscreen_suppressed = scenario == 3;
            app.settings["PauseNotifications"] = json!(scenario == 2);
            sample(&mut app, 60_000);
            assert!(!app.alerts.pending(), "suppressed scenario {scenario}");
        }
        app.fullscreen_suppressed = false;
        app.settings["PauseNotifications"] = json!(false);
        app.tick_reminder_plugins(screen_time::Sample { active_ms: 60_000, continuous: true }, true);
        assert!(!app.alerts.pending(), "a fullscreen app must not wake the island");
        sample(&mut app, 1);
        assert!(!app.alerts.pending(), "no catch-up after suppression");
        sample(&mut app, 59_999);
        assert!(app.alerts.next_island_only());
        assert!(app.alerts.pop_next().is_none(), "never open the independent taskbar popup");
        configure(&mut app, json!({"id":Water.id(),"enabled":false}));
        let (base, radius) = app.shape();
        assert!(app.alerts.begin_at(base, radius, app.layout.host, base.y, 0., false, true));
        let alert = app.alerts.active.as_ref().unwrap();
        assert_eq!(alert.key, Stand.alert_key());
        assert!(alert.height > 48., "dedicated expanded card");
        assert!(!app.alerts.pending(), "turning water off retracts its pending reminder");
        configure(&mut app, json!({"id":Stand.id(),"enabled":false}));
        app.alerts.tick(base, radius, 1., false);
        assert!(!app.alerts.visible(), "turning stand off retracts its visible card");
        sample(&mut app, 60_000);
        assert!(!app.alerts.pending());
    }

    #[test]
    fn reveal_from_strip_or_mini_relays_live_lyric_immediately_without_blank_frame() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.opacity = 1.;
        a.settings["Animation"] = json!(true);
        a.settings["HiddenDisplay"] = json!("Strip");
        a.snapshot["track"] = json!({"id":"relay-1","title":"Song","artist":"Singer","durationSeconds":180.});
        a.snapshot["isPlaying"] = json!(true);
        a.snapshot["frame"] = json!({"currentLine":"第一句歌词还没唱完","currentTranslation":"","nextLine":"第二句歌词"});
        a.poll();
        assert_eq!(a.lyric, "第一句歌词还没唱完");

        // 场景 A：缩成蓝条期间同一句未唱完 -> 还原依旧承接该句，且首帧完整清晰可见
        a.hide_by_gesture();
        a.lyric_start = Instant::now() - Duration::from_millis(260);
        a.reveal_hidden_edge();
        assert_eq!(a.lyric, "第一句歌词还没唱完");
        assert!(a.previous_lyric.is_empty());
        assert!(a.lyric_start.elapsed() >= Duration::from_millis(240));
        assert!(!a.expanded);

        // 场景 B：缩成蓝条期间切到下一句 -> 还原立即显示下一句，绝不先闪黑空框或滞留上一句
        a.hide_by_gesture();
        a.snapshot["frame"] = json!({"currentLine":"已经切到下一句歌词","currentTranslation":"","nextLine":""});
        a.reveal_hidden_edge();
        assert_eq!(a.lyric, "已经切到下一句歌词");
        assert!(a.previous_lyric.is_empty());
        assert!(a.lyric_start.elapsed() >= Duration::from_millis(240));
    }

    #[test]
    fn right_click_collapse_always_animates_to_strip_even_if_fading() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.settings["Animation"] = json!(true);
        a.settings["HiddenDisplay"] = json!("Strip");
        a.opacity = 0.0; // 模拟刚醒来或处于低透明度状态
        a.enter_hidden_edge();
        assert!(a.user_hidden && a.hidden_edge());
        assert!(a.island_morph.active());
        assert_eq!(a.island_morph.mode(), morph_transition::IslandMode::Strip);
        let p0 = a.island_morph.presentation(0., a.layout.host);
        assert!(p0.rect.w > 120.);
    }

    #[test]
    fn left_click_strip_morphs_directly_into_card() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.opacity = 1.0;
        a.settings["Animation"] = json!(true);
        a.settings["HiddenDisplay"] = json!("Strip");
        a.hide_by_gesture();
        assert!(a.hidden_edge());
        a.reveal_hidden_edge_to_card();
        assert!(!a.user_hidden && a.expanded && a.held);
        assert!(a.island_morph.active());
        assert_eq!(a.island_morph.mode(), morph_transition::IslandMode::Card);
        // `IslandMorph` stores the transition start as an absolute
        // `App::start.elapsed()` timestamp taken after `poll()` and
        // `position()` inside `reveal_hidden_edge_to_card`. Sampling the
        // absolute 0.25 s can therefore land *before* the transition start
        // when the host is loaded, which reads as the resting capsule and made
        // this fixture flaky. Sample 0.25 s ahead of the current clock instead:
        // that is always at least 0.25 s after the stored start, so the
        // assertion still exercises a genuine in-flight card morph.
        let now = a.start.elapsed().as_secs_f64();
        let p_mid = a.island_morph.presentation(now + 0.25, a.layout.host);
        assert!(p_mid.rect.h > 40. && p_mid.card_mix > 0.1);
    }
}

#[cfg(test)]
mod mini_behavior_tests {
    use super::*;
    #[test]
    fn mini_defaults_and_validation_survive_serialization() {
        let s = config::defaults();
        assert_eq!(s["IslandSizeMode"], "Classic");
        let mini =
            config::validate_setting(json!({"key":"IslandSizeMode","value":"Mini","settings":s}))
                .unwrap();
        let restored: Value = serde_json::from_slice(&serde_json::to_vec(&mini).unwrap()).unwrap();
        assert_eq!(restored["IslandSizeMode"], "Mini");
        assert!(config::validate_setting(
            json!({"key":"IslandSizeMode","value":true,"settings":restored})
        )
        .is_err());
    }
    #[test]
    fn quota_satellite_uses_the_next_activity_instead_of_music() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.components = vec!["music".into(), agent_island::ID.into()];
        a.selected = "music".into();
        assert_eq!(a.scene().auxiliary_kind, agent_island::KIND);
        assert!(!a.scene().auxiliary_running);
        a.selected = agent_island::ID.into();
        assert_eq!(a.scene().auxiliary_kind, 0);
        a.components.insert(1, "timer:sample".into());
        a.selected = "music".into();
        assert_eq!(a.scene().auxiliary_kind, 1);
    }
    #[test]
    fn mini_hit_region_has_no_satellite_or_invisible_cover() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.settings["IslandSizeMode"] = json!("Mini");
        a.layout.set_compact(260., 20.);
        a.opacity = 1.;
        a.frame = Frame::hidden(a.options());
        a.timers.create(&json!({"mode":"stopwatch"})).unwrap();
        a.refresh_components();
        let c = a.layout.capsule;
        assert_eq!(a.hit(c.x + 12., c.y + 10.), 0);
        assert_eq!(a.hit(c.x + 100., c.y + 21.), -1);
        let sat = a.layout.satellite();
        assert_eq!(a.hit(sat.x + sat.w / 2., sat.y + sat.h / 2.), -1);
        assert!(a.can_swipe(0));
    }
    #[test]
    fn collapsed_modules_share_the_fixed_size_with_or_without_translation() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.settings["AutoCompactWidth"] = json!(false);
        for (mode, height) in [("Mini", compact::MINI_HEIGHT), ("Classic", compact::CLASSIC_HEIGHT)] {
            a.settings["IslandSizeMode"] = json!(mode);
            for translation in ["景色转瞬即逝", ""] {
                a.snapshot["frame"]["currentTranslation"] = json!(translation);
                a.refresh_lyric_translation();
                for module in ["music", "timer:test", "todos", "update", "plugin:test", resident::ID, agent_island::ID] {
                    a.selected = module.into();
                    assert_eq!(unsafe { a.measure_compact_layout() }.unwrap(), (260., height), "{mode}/{module}");
                }
            }
        }
    }
    #[test]
    fn classic_and_mini_share_the_expanded_frame_and_music_targets() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.opacity = 1.;
        a.expanded = true;
        a.frame = Frame::expanded();
        for width in [140., 260., 480.] {
            a.settings["CompactWidth"] = json!(width);
            for name in [
                "SideBySide",
                "Separated",
                "LyricFocus",
                "LyricRight",
                "Immersive",
            ] {
                a.settings["MusicExpandedLayout"] = json!(name);
                a.music_mix = layout::MusicLayout::from_setting(name).position();
                a.cursor_inside = true;
                a.music_controls.snap(1.);
                let mut dimensions = None;
                for mode in ["Classic", "Mini"] {
                    a.settings["IslandSizeMode"] = json!(mode);
                    a.rebuild_layout();
                    let g = a.music_geometry();
                    let d = (a.layout.card.w, a.layout.card.h);
                    if let Some(expected) = dimensions {
                        assert_eq!(d, expected, "{name}/{mode}");
                    } else {
                        dimensions = Some(d);
                    }
                    for (id, r) in g.buttons {
                        let x = a.layout.card.x + r.x + r.w / 2.;
                        let y = a.layout.card.y + r.y + r.h / 2.;
                        if a.a1_music() && id == 7 {
                            let audio = g.buttons.iter().find(|(button, _)| *button == 16).unwrap().1;
                            assert!(r.x + r.w <= audio.x);
                        }
                        assert_eq!(a.hit(x, y), id, "{name}/{mode}/{id}");
                    }
                    let r = g.progress_hit;
                    assert_eq!(
                        a.hit(
                            a.layout.card.x + r.x + r.w / 2.,
                            a.layout.card.y + r.y + r.h / 2.
                        ),
                        10
                    );
                }
            }
        }
    }
    #[test]
    fn every_activity_uses_the_music_frame_in_both_size_modes() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        for mode in ["Classic", "Mini"] {
            a.settings["IslandSizeMode"] = json!(mode);
            let expected = lyric_core::island_layout::CARD_HEIGHT;
            for selected in ["music", "update", "timer:test", "todos"] {
                a.selected = selected.into();
                a.panel = if selected == "music" {
                    None
                } else {
                    Some(Default::default())
                };
                assert_eq!(a.card_height(), expected, "{mode}/{selected}");
            }
        }
    }
    #[test]
    fn acrylic_tool_and_resident_cards_use_the_shared_expanded_geometry() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.settings["IslandMaterial"] = json!("SmokedCrystal");
        for (selected, kind) in [("timer:test", 1), ("todos", 2), ("update", 3), ("plugin:test", 4), (resident::ID, resident::KIND)] {
            a.selected = selected.into();
            a.panel = Some(activities::Panel { kind, ..Default::default() });
            assert!(a.a1_panel_shell(), "{selected}");
            assert_eq!((a.card_width(), a.card_height()), (lyric_core::island_layout::CARD_WIDTH, lyric_core::island_layout::CARD_HEIGHT), "{selected}");
        }
        a.selected = "todos".into();
        a.panel = Some(activities::Panel { kind: 2, ..Default::default() });
        a.settings["IslandMaterial"] = json!("LightField");
        assert!(a.a1_panel_shell(), "展开卡面板几何与材质选择无关，统一采用 ColorOS 17 卡片壳体");
        assert_eq!(a.card_width(), lyric_core::island_layout::CARD_WIDTH);
        a.settings["IslandMaterial"] = json!("SmokedCrystal");
        a.settings["DynamicColorHighContrast"] = json!(true);
        assert!(!a.a1_panel_shell());
        a.settings["DynamicColorHighContrast"] = json!(false);
        a.settings["IslandSizeMode"] = json!("Mini");
        assert!(a.a1_panel_shell(), "expanded Mini shares the A1 card geometry");
    }
}

#[cfg(test)]
mod stable_layout_tests {
    use super::*;
    #[test]
    fn disabling_animation_applies_the_new_bounds_in_the_same_frame() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.settings["Animation"] = json!(false);
        a.dirty = false;
        a.apply_compact_target(300., 44.);
        assert_eq!((a.layout.capsule.w, a.layout.capsule.h), (300., 44.));
        assert!(a.dirty);
        a.settings["IslandSizeMode"] = json!("Mini");
        a.apply_compact_target(240., 14.);
        assert_eq!((a.layout.capsule.w, a.layout.capsule.h), (240., 14.));
    }
    #[test]
    fn rebuilding_for_a_setting_preserves_the_live_capsule_width() {
        for mini in [false, true] {
            let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
            a.settings["IslandSizeMode"] = json!(if mini { "Mini" } else { "Classic" });
            a.compact_size = compact::Resize::new(390., if mini { 14. } else { 40. });
            a.rebuild_layout();
            assert_eq!(a.layout.capsule.w, 390.);
            assert_eq!(a.layout.capsule.h, if mini { 14. } else { 40. });
        }
    }
}

#[cfg(test)]
mod appearance_update_tests {
    use super::*;
    #[test]
    fn dragging_previews_without_saving_or_mutating_other_preferences() {
        unsafe {
            let mut app = App::new(PathBuf::new(), PathBuf::new(), true);
            let original = app.settings.clone();
            let reply=app.request(json!({"version":1,"command":"previewAppearance","value":{"key":"AcrylicCardFrost","value":90.}}));
            assert_eq!(reply["success"], true);
            assert_eq!(app.settings, original);
            assert_eq!(app.scene().acrylic_card_frost, 90.);
            assert!(app.dirty);
            assert_eq!(app.request(json!({"version":1,"command":"previewAppearance","value":{"key":"CoverBackground","value":true}}))["success"],false);
            assert_eq!(app.request(json!({"version":1,"command":"previewAppearance","value":{"key":"AcrylicCardFrost","value":101.}}))["success"],false);
            assert_eq!(app.scene().acrylic_card_frost, 90.);
            let generation = app.renderer_generation;
            let reply=app.request(json!({"version":1,"command":"update","value":{"key":"AcrylicCardFrost","value":25.}}));
            assert_eq!(reply["success"], true);
            assert_eq!(app.settings["AcrylicCardFrost"], 25.);
            assert!(app.acrylic_preview.get("AcrylicCardFrost").is_none());
            assert_eq!(app.scene().acrylic_card_frost, 25.);
            assert_eq!(app.renderer_generation, generation);
            app.request(json!({"version":1,"command":"update","value":{"key":"ExpandedMonetEnabled","value":true}}));
            app.request(json!({"version":1,"command":"update","value":{"key":"ExpandedCoverOverlay","value":true}}));
            for enabled in [false, true] {
                app.request(json!({"version":1,"command":"update","value":{"key":"CoverBackground","value":enabled}}));
                assert_eq!(app.scene().cover_background, enabled);
                assert!(app.scene().expanded_cover_background);
                assert!(app.scene().cover_overlay);
            }
        }
    }
}

#[cfg(test)]
mod progress_rail_tests {
    use super::*;
    #[test]
    fn every_layout_and_both_card_sizes_share_the_four_pixel_rail() {
        unsafe {
            let mut app = App::new(PathBuf::new(), PathBuf::new(), true);
            for size in ["Classic", "Mini"] {
                app.settings["IslandSizeMode"] = json!(size);
                for layout in ["SideBySide", "Separated", "LyricFocus", "LyricRight"] {
                    app.settings["MusicExpandedLayout"] = json!(layout);
                    let g = app.music_geometry();
                    assert_eq!(g.track.h, 4., "{size} {layout}");
                    assert!(g.elapsed.x <= g.track.x + 1. || size == "Mini");
                    assert!(g.total.x + g.total.w >= g.track.x + g.track.w - 1. || size == "Mini");
                }
            }
        }
    }
}

#[cfg(test)]
mod translation_button_tests {
    use super::*;
    /// Hiding the 译 button must remove the paint and the pointer target together; a
    /// transparent hot spot would toggle the language from a place with no visible button.
    #[test]
    fn hiding_the_translation_button_removes_paint_and_hit_target() {
        unsafe {
            let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
            a.opacity = 1.;
            a.expanded = true;
            a.settings["MusicExpandedLayout"] = json!("SideBySide");
            a.music_mix = 0.;
            a.frame = Frame::expanded();
            a.transition = None;
            let c = a.layout.card;
            let g = a.music_geometry();
            let button = g
                .buttons
                .iter()
                .find(|(id, _)| *id == 6)
                .expect("expanded card keeps a 译 slot")
                .1;
            let (x, y) = (
                c.x + button.x + button.w / 2.,
                c.y + button.y + button.h / 2.,
            );
            a.settings["TranslationButton"] = json!(true);
            assert_eq!(a.hit(x, y), 6);
            assert!(a.scene().translation_button);
            a.settings["TranslationButton"] = json!(false);
            assert_eq!(a.hit(x, y), 0);
            assert!(!a.scene().translation_button);
            let before = (
                a.settings["Translation"].clone(),
                a.settings["CompactTranslation"].clone(),
            );
            a.activate(6);
            assert_eq!(
                (
                    a.settings["Translation"].clone(),
                    a.settings["CompactTranslation"].clone()
                ),
                before
            );
            a.settings["TranslationButton"] = json!(true);
            assert_eq!(a.hit(x, y), 6);
        }
    }
}

#[cfg(test)]
mod immersive_hover_tests {
    use super::*;
    fn app() -> App {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.opacity = 1.;
        a.expanded = true;
        a.frame = Frame::expanded();
        a.settings["MusicExpandedLayout"] = json!("Immersive");
        a.music_mix = 4.;
        a.rebuild_layout();
        a
    }
    #[test]
    fn hidden_music_controls_have_no_progress_or_button_hotspots() {
        let mut a = app();
        let c = a.layout.card;
        let g = a.music_geometry();
        for (_, r) in g.buttons {
            assert_eq!(a.hit(c.x + r.x + r.w / 2., c.y + r.y + r.h / 2.), 0);
        }
        let r = g.progress_hit;
        assert_eq!(a.hit(c.x + r.x + 10., c.y + r.y + 5.), 0);
        assert_eq!(a.scene().controls_opacity, 0.);
        a.cursor_inside = true;
        a.music_controls.snap(1.);
        for (id, r) in g.buttons {
            assert_eq!(a.hit(c.x + r.x + r.w / 2., c.y + r.y + r.h / 2.), id);
        }
        assert_eq!(a.hit(c.x + r.x + 10., c.y + r.y + 5.), 10);
        a.cursor_inside = false;
        assert_eq!(a.hit(c.x + r.x + 10., c.y + r.y + 5.), 0);
    }
    #[test]
    fn timeline_drag_keeps_controls_until_release_and_reduced_motion_settles() {
        let mut a = app();
        a.music_controls.snap(1.);
        a.seeking = true;
        assert!(a.music_controls_visible());
        a.seeking = false;
        assert!(!a.music_controls_visible());
        a.music_controls.target = 0.;
        for _ in 0..180 {
            a.music_controls.tick(1. / 60., false);
        }
        assert!(a.music_controls.settled());
        assert_eq!(a.music_controls.value, 0.);
        a.music_controls.target = 1.;
        a.music_controls.tick(1. / 60., true);
        assert_eq!(a.music_controls.value, 1.);
        assert!(a.music_controls.settled());
    }
    #[test]
    fn header_artwork_is_removed_but_title_open_and_lyric_context_remain() {
        let mut a = app();
        let c = a.layout.card;
        assert_eq!(a.hit(c.x + 44., c.y + 40.), 0);
        a.settings["MusicClickOpenApp"] = json!(true);
        assert_eq!(a.hit(c.x + 44., c.y + 40.), 13);
        a.snapshot["frame"] =
            json!({"previousLine":"previous","nextLine":"next","currentTranslation":"translation"});
        let s = a.scene();
        assert_eq!(
            (s.previous_context, s.next_context, s.secondary),
            ("previous", "next", "translation")
        );
        let height = a.layout.card.h;
        a.cursor_inside = true;
        a.music_controls.snap(1.);
        assert_eq!(a.layout.card.h, height);
        assert_eq!(a.scene().controls_opacity, 1.);
    }
}

#[cfg(test)]
mod netease_seek_request_tests {
    use super::*;
    #[test]
    fn ipc_seek_requires_numeric_seconds_and_accepts_valid_demo_position() {
        unsafe {
            let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
            for value in [
                json!({"action":"seek"}),
                json!({"action":"seek","seconds":"12"}),
                json!({"action":"seek","seconds":null}),
                json!({"action":"seek","seconds":-1.}),
            ] {
                assert_eq!(
                    a.request(json!({"version":1,"command":"media","value":value}))["success"],
                    false
                );
            }
            let reply = a.request(
                json!({"version":1,"command":"media","value":{"action":"seek","seconds":72.5}}),
            );
            assert_eq!(reply["success"], true);
            assert_eq!(a.snapshot["positionSeconds"], 72.5);
            a.demo = false;
            assert_eq!(
                a.request(
                    json!({"version":1,"command":"media","value":{"action":"seek","seconds":12.}})
                )["success"],
                false
            );
        }
    }
}

#[cfg(test)]
mod timer_boundary_tests {
    use super::*;
    fn app() -> App {
        App::new(PathBuf::new(), PathBuf::new(), true)
    }
    fn flow() -> Value {
        json!({"mode":"workflow","stages":[{"name":"学习","seconds":60},{"name":"休息","seconds":60},{"name":"学习","seconds":60}]})
    }
    #[test]
    fn resume_settles_paused_time_without_resetting_other_clocks() {
        let mut a = app();
        let id = a.timers.create(&flow()).unwrap();
        a.timers.action(&id, "pause").unwrap();
        a.timers.create(&json!({"mode":"stopwatch"})).unwrap();
        a.last_timer = Instant::now() - Duration::from_secs(300);
        unsafe {
            assert_eq!(a.request(json!({"version":1,"command":"timerAction","value":{"id":id,"action":"resume","revision":2}}))["success"],true);
        }
        assert_eq!(a.timers.items[0].elapsed_ms, 0);
        assert!(a.timers.items[1].elapsed_ms >= 300_000);
        let now = a.last_timer + Duration::from_secs(1);
        a.advance_timers(now);
        assert!((1000..=1001).contains(&a.timers.items[0].elapsed_ms));
        assert_eq!(a.timers.items[0].workflow.as_ref().unwrap().stage_index, 0);
    }
    #[test]
    fn next_does_not_inherit_time_spent_waiting() {
        let mut a = app();
        let id = a.timers.create(&flow()).unwrap();
        a.timers.advance(60_000);
        let revision = a.timers.items[0].revision;
        a.last_timer = Instant::now() - Duration::from_secs(600);
        unsafe {
            assert_eq!(a.request(json!({"version":1,"command":"timerAction","value":{"id":id,"action":"next","revision":revision}}))["success"],true);
        }
        assert_eq!(a.timers.items[0].workflow.as_ref().unwrap().stage_index, 1);
        assert_eq!(a.timers.items[0].elapsed_ms, 0);
        let now = a.last_timer + Duration::from_secs(1);
        a.advance_timers(now);
        assert!(a.timers.items[0].running);
        assert!(!a.timers.items[0].workflow.as_ref().unwrap().waiting);
        assert!((1000..=1001).contains(&a.timers.items[0].elapsed_ms));
    }
    #[test]
    fn new_timer_does_not_inherit_the_previous_idle_gap() {
        let mut a = app();
        a.last_timer = Instant::now() - Duration::from_secs(600);
        unsafe {
            assert_eq!(a.request(json!({"version":1,"command":"timerCreate","value":{"mode":"pomodoro","focus":2,"rest":1,"rounds":3}}))["success"],true);
        }
        let now = a.last_timer + Duration::from_millis(500);
        a.advance_timers(now);
        assert_eq!(a.timers.items[0].phase, "focus");
        assert!((500..=501).contains(&a.timers.items[0].elapsed_ms));
        assert_eq!(a.timers.items[0].round, 1);
    }
    #[test]
    fn native_duplicate_skip_is_rejected() {
        let mut a = app();
        let id = a.timers.create(&flow()).unwrap();
        let command = json!({"version":1,"command":"timerAction","value":{"id":id,"action":"skip","revision":1}});
        unsafe {
            assert_eq!(a.request(command.clone())["success"], true);
            assert_eq!(a.request(command)["success"], false);
        }
        assert_eq!(a.timers.items[0].workflow.as_ref().unwrap().stage_index, 1);
        assert_eq!(a.timers.items[0].clock(), "01:00");
    }
    #[test]
    fn primary_button_cannot_turn_a_stale_pause_into_next() {
        let mut a = app();
        let id = a.timers.create(&flow()).unwrap();
        a.selected = format!("timer:{id}");
        a.last_timer = Instant::now() - Duration::from_secs(120);
        a.active_timer_action("toggle");
        let t = &a.timers.items[0];
        assert_eq!(t.workflow.as_ref().unwrap().stage_index, 0);
        assert!(t.workflow.as_ref().unwrap().waiting);
        assert!(!t.running);
        assert!(a.error.is_some());
    }
}

#[cfg(test)]
mod custom_composition_tests {
    use super::*;
    #[test]
    fn reordered_native_targets_follow_paint_in_both_size_modes() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.opacity = 1.;
        a.expanded = true;
        a.frame = Frame::expanded();
        a.settings["Animation"] = json!(false);
        a.settings["TranslationButton"] = json!(true);
        a.music_custom.enabled = true;
        a.music_custom.move_module(5, 0);
        for mode in ["Classic", "Mini"] {
            a.settings["IslandSizeMode"] = json!(mode);
            a.rebuild_layout();
            let g = a.music_geometry();
            assert!(a.layout.host.h >= g.height + 48.);
            assert_eq!(a.scene().custom_geometry.unwrap().buttons, g.buttons);
            for (id, r) in g.buttons {
                assert_eq!(
                    a.hit(
                        a.layout.card.x + r.x + r.w / 2.,
                        a.layout.card.y + r.y + r.h / 2.
                    ),
                    id
                );
            }
            let r = g.progress_hit;
            assert_eq!(
                a.hit(
                    a.layout.card.x + r.x + r.w / 2.,
                    a.layout.card.y + r.y + r.h / 2.
                ),
                10
            );
        }
    }
    #[test]
    fn hidden_controls_and_progress_leave_no_stale_hotspots() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.opacity = 1.;
        a.expanded = true;
        a.frame = Frame::expanded();
        a.music_custom.enabled = true;
        a.music_custom.controls = vec![4];
        for s in &mut a.music_custom.modules {
            if ![
                lyric_core::custom_layout::Module::Header,
                lyric_core::custom_layout::Module::Controls,
            ]
            .contains(&s.kind)
            {
                s.visible = false;
            }
        }
        a.rebuild_layout();
        let g = a.music_geometry();
        assert_eq!(g.progress_hit.w, 0.);
        assert_eq!(g.buttons.iter().filter(|(_, r)| r.w > 0.).count(), 1);
        for x in (0..a.layout.card.w as usize).step_by(10) {
            for y in (0..a.layout.card.h as usize).step_by(10) {
                assert!(![2, 3, 5, 6, 9, 10, 14, 15]
                    .contains(&a.hit(a.layout.card.x + x as f64, a.layout.card.y + y as f64)));
            }
        }
    }
    #[test]
    fn enabling_custom_layout_keeps_the_music_card_frame() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        for mix in [0., 1., 2., 3., 4.] {
            for font in [11., 14., 20.] {
                a.music_mix = mix;
                a.settings["FontSize"] = json!(font);
                a.music_custom.enabled = false;
                a.rebuild_layout();
                let original = (a.layout.card.w, a.layout.card.h, a.layout.host.h);
                a.music_custom.enabled = true;
                a.music_custom.set_element(36, 220., 600., None);
                a.rebuild_layout();
                assert_eq!(original, (a.layout.card.w, a.layout.card.h, a.layout.host.h));
            }
        }
    }
    #[test]
    fn custom_retarget_starts_at_the_presented_geometry_and_reduced_motion_is_immediate() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        let from = a.music_geometry();
        a.music_custom.enabled = true;
        a.music_custom.move_module(5, 0);
        a.custom_from = Some(from);
        a.custom_start = Instant::now();
        let first = a.music_geometry();
        assert!((first.buttons[3].1.y - from.buttons[3].1.y).abs() < 0.5);
        a.custom_from = None;
        a.settings["Animation"] = json!(false);
        assert_eq!(
            a.music_geometry().buttons,
            a.music_custom.geometry(a.layout.card.w, 1., 14., a.music_mix).buttons
        );
    }
}

#[cfg(test)]
mod transient_exit_tests {
    use super::*;
    fn idle() -> App {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.snapshot = json!({"track":null,"isPlaying":false});
        a.opacity = 1.;
        a.fade_to = 1.;
        a.display_wanted = true;
        a
    }
    #[test]
    fn idle_notice_never_hands_over_to_an_empty_music_capsule() {
        let mut a = idle();
        let (r, rad) = a.shape();
        a.banner.show(
            notifications::Notice::default(),
            r,
            rad,
            a.layout.host.w,
            80.,
            0.,
            true,
        );
        a.banner.dismiss(r, rad, 0.4, true, a.base_needed());
        for i in 0..50 {
            let t = 0.4 + i as f64 / 60.;
            assert!(a.scene().transient_only);
            a.banner.tick(r, rad, t, false, true, a.base_needed());
            if !a.banner.visible() {
                a.finish_transient();
                assert_eq!(a.opacity, 0.);
                assert!(!a.display_wanted);
                assert!(a.hide_at.is_none());
                return;
            }
        }
        panic!("notification exit did not settle");
    }
    #[test]
    fn playback_arriving_during_exit_restores_the_live_capsule() {
        let mut a = idle();
        a.snapshot = json!({"track":{"id":"song","title":"音乐"},"isPlaying":true});
        assert!(a.base_needed());
        assert!(!a.scene().transient_only);
        a.finish_transient();
        assert_eq!(a.opacity, 1.);
    }
    #[test]
    fn paused_track_follows_visibility_preference_and_running_timer_wins() {
        let mut a = idle();
        a.snapshot = json!({"track":{"id":"song","title":"音乐"},"isPlaying":false});
        assert!(!a.base_needed());
        a.settings["HideWhenPaused"] = json!(false);
        assert!(a.base_needed());
        a.settings["HideWhenPaused"] = json!(true);
        a.held = true;
        assert!(a.base_needed());
    }
    #[test]
    fn queued_notice_and_active_hint_prevent_early_surface_retirement() {
        let mut a = idle();
        a.queue.push_back(Queued {
            notice: Default::default(),
            todo: None,
            chime: false,
        });
        a.finish_transient();
        assert_eq!(a.opacity, 1.);
        a.queue.clear();
        let (r, rad) = a.shape();
        a.osd_banner
            .show_compact(Default::default(), r, rad, a.layout.host.w, 0., false);
        a.finish_transient();
        assert_eq!(a.opacity, 1.);
        a.osd_banner.dismiss(r, rad, 0., false, a.base_needed());
        a.osd_banner.tick(r, rad, 1., false, false, a.base_needed());
        a.finish_transient();
        assert_eq!(a.opacity, 0.);
    }
    #[test]
    fn notice_wakes_hidden_island_and_restores_hidden_after_dismiss() {
        let mut a = idle();
        a.hide_by_gesture();
        assert!(a.user_hidden);
        assert!(a.wake_for_transient_notice());
        assert!(!a.user_hidden && a.restore_hidden);
        a.show_notice(
            notifications::Notice {
                app_id: "QQNT".into(),
                app_name: "QQ".into(),
                title: "测试消息".into(),
                body: "手动隐藏期间也能正常提醒".into(),
                ..Default::default()
            },
            false,
            None,
            false,
        );
        assert!(a.banner.visible());
        let (r, rad) = a.shape();
        a.banner.dismiss(r, rad, 0., false, a.base_needed());
        a.banner.tick(r, rad, 1., false, false, a.base_needed());
        a.finish_transient();
        assert!(a.user_hidden && !a.restore_hidden);
        assert!(a.hidden_edge());
        assert_eq!(a.opacity, 1.);
    }
    #[test]
    fn edge_hover_reveal_defaults_off_and_respects_dwell_and_auto_hide() {
        let mut a = idle();
        assert_eq!(a.flag("EdgeHoverRevealEnabled", false), false);
        assert_eq!(a.scene().background_opacity, 1.);
        a.settings["IslandOpacity"] = json!(65.);
        assert!((a.scene().background_opacity - 0.65).abs() < 0.01);
        let mon = RECT { left: 0, top: 0, right: 1920, bottom: 1080 };
        assert!(edge_hit_test(POINT { x: 960, y: 2 }, mon, 260., 0.5, 1.));
        assert!(!edge_hit_test(POINT { x: 960, y: 40 }, mon, 260., 0.5, 1.));
        a.settings["HiddenDisplay"] = json!("None");
        a.hide_by_gesture();
        let t0 = Instant::now();
        a.step_edge_reveal(true, false, t0);
        assert!(!a.edge_revealed);
        a.step_edge_reveal(true, false, t0 + Duration::from_millis(200));
        assert!(a.edge_revealed && a.fade_to == 1.);
        a.step_edge_reveal(false, false, t0 + Duration::from_millis(300));
        assert!(a.edge_revealed);
        a.step_edge_reveal(false, false, t0 + Duration::from_millis(1300));
        assert!(!a.edge_revealed && a.fade_to == 0. && a.user_hidden);
    }
}

#[cfg(test)]
mod manual_retirement_tests {
    use super::*;
    #[test]
    fn closing_a_tray_expansion_keeps_its_content_and_defers_retirement_until_settled() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.snapshot = json!({"track":null,"isPlaying":false});
        a.held = true;
        a.expanded = true;
        a.frame = Frame::expanded();
        a.opacity = 1.;
        a.fade_to = 1.;
        a.display_wanted = true;
        assert!(!a.scene().transient_only);
        a.held = false;
        a.retarget(false);
        // The collapse transition owns the surface first: the window must stay
        // fully opaque so the morph is visible instead of blinking transparent.
        assert_eq!(a.fade_to, 1.);
        assert_eq!(a.opacity, 1.);
        assert!(!a.display_wanted);
        assert!(a.hide_at.is_some_and(|t| t > Instant::now()));
        assert!(a.transition.is_some());
        assert!(!a.scene().transient_only);
        assert!(!a.scene().lyric.trim().is_empty());
    }
    #[test]
    fn fade_out_is_ignored_while_a_transition_owns_the_surface() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.snapshot = json!({"track":null,"isPlaying":false});
        a.expanded = true;
        a.frame = Frame::expanded();
        a.opacity = 1.;
        a.fade_to = 1.;
        a.transition = Some(Transition::new(false, Frame::expanded(), a.options(), Default::default(), false));
        a.fade(0.);
        assert_eq!(a.fade_to, 1.);
    }
    #[test]
    fn expanding_during_a_fade_out_restores_the_opacity_target() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.snapshot = json!({"track":null,"isPlaying":false});
        a.expanded = false;
        a.frame = Frame::hidden(a.options());
        a.opacity = 0.4;
        a.fade_from = 1.;
        a.fade_to = 0.;
        a.fade_start = Instant::now();
        a.display_wanted = false;
        a.retarget(true);
        assert_eq!(a.fade_to, 1.);
        assert!(a.display_wanted);
        assert!(a.hide_at.is_none());
        assert!(a.transition.is_some());
    }
    #[test]
    fn transient_finish_does_not_zero_opacity_mid_transition() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.snapshot = json!({"track":null,"isPlaying":false});
        a.expanded = true;
        a.frame = Frame::expanded();
        a.opacity = 1.;
        a.fade_to = 1.;
        a.transition = Some(Transition::new(false, Frame::expanded(), a.options(), Default::default(), false));
        a.finish_transient();
        assert_eq!(a.opacity, 1.);
        assert!(a.hide_at.is_some());
    }
    #[test]
    fn closing_playing_music_preserves_the_capsule() {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.snapshot = json!({"track":{"id":"song","title":"海边来信"},"isPlaying":true});
        a.expanded = true;
        a.frame = Frame::expanded();
        a.opacity = 1.;
        a.fade_to = 1.;
        a.retarget(false);
        assert_eq!(a.fade_to, 1.);
        assert!(a.base_needed());
        assert!(!a.scene().transient_only);
    }
}

// Stable C ABI; no Rust values or allocator ownership cross the DLL boundary.
#[no_mangle]
pub extern "C" fn dotisle_module_abi() -> u32 { 1 }
#[no_mangle]
pub extern "C" fn dotisle_module_run() -> i32 {
    match std::panic::catch_unwind(main) { Ok(()) => 0, Err(_) => 1 }
}

#[no_mangle]
pub extern "C" fn dotisle_module_kind() -> u32 { 1 }

fn describe_only(_:serde_json::Value)->std::result::Result<serde_json::Value,String>{Err("bootstrap module has no service commands".into())}
dotisle_module_api::export_service!("core",describe_only);

fn edge_hit_test(cursor: POINT, monitor: RECT, capsule_w: f64, center_x: f64, scale: f64) -> bool {
    let top_band = (6. * scale).round().max(4.) as i32;
    if cursor.y < monitor.top || cursor.y > monitor.top + top_band {
        return false;
    }
    let mw = (monitor.right - monitor.left).max(1) as f64;
    let cx = monitor.left as f64 + mw * center_x.clamp(0.05, 0.95);
    let half = ((capsule_w * 0.65).max(110.) * scale).round();
    (cursor.x as f64 - cx).abs() <= half
}

fn weather_description(code:u64)->&'static str{match code{0=>"晴",1..=3=>"多云",45|48=>"有雾",51..=67|80..=82=>"有雨",71..=77|85|86=>"有雪",95..=99=>"雷雨",_=>"天气"}}

#[cfg(test)]
mod resident_tests {
    use super::*;
    fn idle() -> App {
        let mut a = App::new(PathBuf::new(), PathBuf::new(), true);
        a.snapshot = json!({"track":null,"isPlaying":false});
        a.expanded = false;
        a.held = false;
        a.settings["IslandKeepVisibleEnabled"] = json!(true);
        a
    }
    #[test]
    fn residency_keeps_idle_surface_after_transients_and_cancels_pending_hide() {
        let mut a = idle();
        a.demo = false;
        a.display_wanted = false;
        a.hide_at = Some(Instant::now());
        a.poll();
        assert!(a.display_wanted && a.base_needed());
        assert!(a.hide_at.is_none());
        a.finish_transient();
        assert_eq!(a.fade_to, 1.);
        assert!(a.resident_idle());
        a.settings["IslandKeepVisibleEnabled"] = json!(false);
        a.finish_transient();
        assert_eq!(a.opacity, 0.);
    }
    #[test]
    fn idle_island_is_opaque_and_interactive_without_music() {
        let mut a = idle();
        a.opacity = 1.;
        assert_eq!(a.scene().background_opacity, 1.);
        assert_eq!(a.scene().opacity, 1.);
        assert_ne!(a.hit(a.layout.capsule.x + a.layout.capsule.w / 2., a.layout.capsule.y + a.layout.capsule.h / 2.), -1);
        a.snapshot = json!({"track":{"id":"song","title":"音乐"},"isPlaying":true});
        assert!(!a.resident_idle());
        a.snapshot["isPlaying"] = json!(false);
        assert!(a.resident_idle());
        let (r, radius) = a.shape();
        a.banner.show(Default::default(), r, radius, a.layout.host.w, 80., 0., false);
        assert!(!a.resident_idle());
    }
    #[test]
    fn verification_restores_manual_hide_even_when_residency_is_enabled() {
        let mut a=idle();a.restore_hidden=true;a.user_hidden=false;a.opacity=1.;
        a.finish_transient();
        assert!(a.user_hidden && !a.restore_hidden);assert!(a.hidden_edge());assert_eq!(a.opacity,1.);
    }
    #[test]
    fn residency_does_not_override_explicit_hide() {
        let mut a = idle();
        a.demo = false;
        a.user_hidden = true;
        a.display_wanted = false;
        a.opacity = 0.; a.fade_to = 0.;
        a.poll();
        assert!(a.display_wanted);
        assert_eq!(a.fade_to, 0.);
    }
}

#[cfg(test)]
mod integrated_taskbar_tests {
    use super::*;

    #[test]
    fn taskbar_music_flyout_has_one_size_at_either_edge() {
        let mut app = App::new(PathBuf::new(), PathBuf::new(), true);
        app.settings["TaskbarModeEnabled"] = json!(true);
        app.expanded = true;
        app.opacity = 1.;
        app.frame = Frame::expanded();
        assert_eq!(app.settings["MusicExpandedLayout"], "Console");
        for preset in ["Console", "SideBySide", "Separated", "LyricFocus"] {
            app.settings["MusicExpandedLayout"] = json!(preset);
            app.music_mix = layout::MusicLayout::from_setting(preset).position();
            for strip_width in [220., 340., 640.] {
                app.settings["TaskbarWidth"] = json!(strip_width);
                for anchor in [layout::Anchor::TaskbarTop, layout::Anchor::TaskbarBottom] {
                    app.rebuild_layout();
                    app.layout.configure_anchor(anchor, 48.);
                    let card = app.layout.card;
                    assert_eq!((card.w, card.h), (lyric_core::island_layout::CARD_WIDTH, lyric_core::island_layout::CARD_HEIGHT));
                    let gap = if app.layout.anchors_bottom() {
                        app.layout.host.h - 48. - card.y - card.h
                    } else {
                        card.y - 48.
                    };
                    assert_eq!(gap, 12.);
                }
            }
        }
    }
}
