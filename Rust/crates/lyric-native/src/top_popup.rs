//! 任务栏模式专属屏幕正上方独立弹窗层（通知、系统状态 OSD、胶囊与验证码提醒照常在屏幕上方居中弹出）。
use std::{
    path::Path,
    time::{Duration, Instant},
};
use windows::{
    core::{w, Result},
    Win32::{
        Foundation::*,
        Graphics::Gdi::*,
        System::LibraryLoader::GetModuleHandleW,
        UI::{HiDpi::*, Input::KeyboardAndMouse::{EnableWindow, GetAsyncKeyState, VK_LBUTTON}, WindowsAndMessaging::*},
    },
};
use crate::{
    capsule_alert::{Alert, WaterLayout, WellnessLayout},
    layout::Rect,
    notifications::Notice,
    renderer::{Material, MaterialTheme, Renderer},
};
use std::sync::{
    atomic::{AtomicU64, Ordering},
    Mutex,
};

/// The card keeps its settled top edge on the work-area top, while the host
/// window additionally carries the full handoff shadow (2.5 * sigma = 70 DIP
/// for the 0/24/56 layer) and the 14 DIP entry travel.
const CARD_PAD_X: f64 = 72.;
const CARD_TOP: f64 = 88.;
const CARD_PAD_BOTTOM: f64 = 72.;

/// Client-space card rect for WM_NCHITTEST: `[left, top, right, bottom,
/// corner radius]` in physical pixels. All zero means nothing is interactive.
static HIT_RECT: Mutex<[i32; 5]> = Mutex::new([0; 5]);
/// Counts WM_LBUTTONDOWN actually delivered to this overlay window so native
/// QA can distinguish OS hit delivery from GetAsyncKeyState polling alone.
static WM_DOWN_COUNT: AtomicU64 = AtomicU64::new(0);

#[derive(Clone, Copy, Debug)]
pub(crate) struct CardPlan {
    pub host_w: f64,
    pub host_h: f64,
    pub card: Rect,
    pub radius: f64,
}

pub(crate) fn plan_card(work_w: f64, width: f64, height: f64) -> CardPlan {
    let w = width.min((work_w - 48.).max(140.)).max(140.);
    let h = height.max(40.);
    CardPlan {
        host_w: w + CARD_PAD_X * 2.,
        host_h: CARD_TOP + h + CARD_PAD_BOTTOM,
        card: Rect::new(CARD_PAD_X, CARD_TOP, w, h),
        // The A2 board measures a circular ~24 DIP contour on tall cards; the
        // short OSD/device cards keep their rounder pill radius.
        radius: crate::popup_acrylic::shell_radius(28., h),
    }
}

/// Monotonic native-input counter exposed to the QA pipe even after the
/// popup content has animated away.
pub(crate) fn down_count() -> u64 {
    WM_DOWN_COUNT.load(Ordering::Relaxed)
}

#[derive(Clone, Debug, PartialEq, Eq)]
enum AlertAction {
    Copy(String),
    RecordHydration,
    Dismiss,
}

/// One action map shared by painting and hit testing. Hydration only reacts on
/// its two painted pills, wellness reminders only on "知道了", and a plain
/// card keeps the original click-anywhere dismissal.
fn alert_action(alert: &Alert, rect: Rect, x: f64, y: f64) -> Option<AlertAction> {
    if let Some(code) = &alert.code {
        return Some(AlertAction::Copy(code.clone()));
    }
    if alert.hydration.is_some() {
        let g = WaterLayout::in_card(rect)?;
        if g.record.contains(x, y) {
            return Some(AlertAction::RecordHydration);
        }
        if g.later.contains(x, y) {
            return Some(AlertAction::Dismiss);
        }
        return None;
    }
    if matches!(alert.icon.as_str(), "WaterReminder" | "StandReminder") {
        let g = WellnessLayout::in_card(rect)?;
        return g.dismiss.contains(x, y).then_some(AlertAction::Dismiss);
    }
    Some(AlertAction::Dismiss)
}

unsafe fn monitor_work_width(monitor: HMONITOR) -> f64 {
    let mut info = MONITORINFO {
        cbSize: std::mem::size_of::<MONITORINFO>() as u32,
        ..Default::default()
    };
    let _ = GetMonitorInfoW(monitor, &mut info);
    let mut d_x = 96u32;
    let mut d_y = 96u32;
    let _ = GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &mut d_x, &mut d_y);
    let scale = d_x.max(96) as f64 / 96.;
    (info.rcWork.right - info.rcWork.left) as f64 / scale
}

fn set_hit_rect(card: Rect, scale: f64) {
    let l = (card.x * scale).floor() as i32;
    let t = (card.y * scale).floor() as i32;
    let r = ((card.x + card.w) * scale).ceil() as i32;
    let b = ((card.y + card.h) * scale).ceil() as i32;
    let radius = ((card.w.min(card.h) / 2.).min(28.) * scale).ceil() as i32;
    if let Ok(mut hit) = HIT_RECT.lock() {
        *hit = [l, t, r, b, radius.max(0)];
    }
}

fn clear_hit_rect() {
    if let Ok(mut hit) = HIT_RECT.lock() {
        *hit = [0; 5];
    }
}

/// DIP-space hit test used to keep the host click-through while the pointer is
/// outside the painted card (and its rounded corners).  WM_NCHITTEST only
/// passes clicks to windows in the same thread, so cross-app click-through
/// must be enforced through WS_EX_TRANSPARENT.
fn rounded_contains(rect: Rect, radius: f64, x: f64, y: f64) -> bool {
    if !rect.contains(x, y) {
        return false;
    }
    let radius = radius.max(0.);
    if radius <= 0. {
        return true;
    }
    let dx = if x < rect.x + radius {
        rect.x + radius - x
    } else if x > rect.x + rect.w - radius {
        x - (rect.x + rect.w - radius)
    } else {
        0.
    };
    let dy = if y < rect.y + radius {
        rect.y + radius - y
    } else if y > rect.y + rect.h - radius {
        y - (rect.y + rect.h - radius)
    } else {
        0.
    };
    dx * dx + dy * dy <= radius * radius
}

fn hit_test_client(x: i32, y: i32) -> bool {
    let Ok(hit) = HIT_RECT.lock() else { return false };
    let [l, t, r, b, radius] = *hit;
    if r <= l || b <= t || x < l || x >= r || y < t || y >= b {
        return false;
    }
    // Clicks in the rounded-corner margin go through to the desktop just like
    // the transparent shadow padding around the card.
    let radius = i64::from(radius.max(0));
    if radius > 0 {
        let dx = if i64::from(x) < i64::from(l) + radius {
            i64::from(l) + radius - i64::from(x)
        } else if i64::from(x) > i64::from(r) - radius {
            i64::from(x) - (i64::from(r) - radius)
        } else {
            0
        };
        let dy = if i64::from(y) < i64::from(t) + radius {
            i64::from(t) + radius - i64::from(y)
        } else if i64::from(y) > i64::from(b) - radius {
            i64::from(y) - (i64::from(b) - radius)
        } else {
            0
        };
        if dx * dx + dy * dy > radius * radius {
            return false;
        }
    }
    true
}

pub enum Event {
    ClickNotice(Notice, Option<String>),
    CopyCode(String),
    /// The hydration "已喝" pill was hit. The app records the serving and then
    /// dismisses this popup; failures keep it visible.
    RecordHydration,
}

/// Test-pipe view of the host so isolated native QA can aim real OS input at
/// the actual painted buttons without relying on PostMessage.
pub struct TestSnapshot {
    pub hwnd: isize,
    pub card: Rect,
    pub radius: f64,
    pub dpi: f32,
    pub opacity: f64,
    pub high_contrast: bool,
    pub notice: bool,
    pub alert_key: Option<String>,
    pub water: Option<WaterLayout>,
    pub wellness: Option<WellnessLayout>,
    pub wm_down: u64,
}

#[derive(Clone)]
enum Content {
    Notice {
        notice: Notice,
        todo: Option<String>,
        rect: Rect,
        radius: f64,
    },
    Alert {
        alert: Alert,
        rect: Rect,
        radius: f64,
    },
    Osd {
        notice: Notice,
        rect: Rect,
        radius: f64,
    },
}

impl Content {
    fn rect(&self) -> Rect {
        match self {
            Self::Notice { rect, .. } | Self::Alert { rect, .. } | Self::Osd { rect, .. } => *rect,
        }
    }
    fn radius(&self) -> f64 {
        match self {
            Self::Notice { radius, .. } | Self::Alert { radius, .. } | Self::Osd { radius, .. } => *radius,
        }
    }
    fn interactive(&self) -> bool {
        !matches!(self, Self::Osd { .. })
    }
}

pub struct Overlay {
    theme: MaterialTheme,
    hwnd: HWND,
    renderer: Option<Renderer>,
    content: Option<Content>,
    opacity: f64,
    alpha_vel: f64,
    motion: f64,
    motion_vel: f64,
    target: f64,
    last_tick: Instant,
    until: Instant,
    animate: bool,
    dirty: bool,
    idle: Instant,
    was_left: bool,
    dpi: f32,
    click_through: bool,
}

impl Overlay {
    pub fn new() -> Self {
        let now = Instant::now();
        Self {
            theme: MaterialTheme::new(Material::SmokedCrystal, false),
            hwnd: HWND::default(),
            renderer: None,
            content: None,
            opacity: 0.,
            alpha_vel: 0.,
            motion: 0.,
            motion_vel: 0.,
            target: 0.,
            last_tick: now,
            until: now,
            animate: true,
            dirty: false,
            idle: now,
            was_left: false,
            dpi: 96.,
            click_through: true,
        }
    }

    pub fn visible(&self) -> bool {
        self.content.is_some() && (self.opacity > 0.001 || self.target > 0.)
    }

    pub fn notice_visible(&self) -> bool {
        self.visible() && matches!(self.content, Some(Content::Notice { .. }))
    }

    pub fn osd_visible(&self) -> bool {
        self.visible() && matches!(self.content, Some(Content::Osd { .. }))
    }

    pub fn alert_visible(&self) -> bool {
        self.visible() && matches!(self.content, Some(Content::Alert { .. }))
    }

    pub fn cancel_alert_prefix(&mut self, prefix: &str) {
        if matches!(&self.content, Some(Content::Alert { alert, .. }) if alert.key.starts_with(prefix)) {
            unsafe { self.clear(); }
        }
    }

    fn set_click_through(&mut self, enabled: bool) {
        if self.click_through == enabled || self.hwnd == HWND::default() {
            return;
        }
        let style = unsafe { GetWindowLongW(self.hwnd, GWL_EXSTYLE) } as u32;
        let next = if enabled {
            style | WS_EX_TRANSPARENT.0
        } else {
            style & !WS_EX_TRANSPARENT.0
        };
        if style != next {
            unsafe { SetWindowLongW(self.hwnd, GWL_EXSTYLE, next as i32) };
        }
        // WS_EX_TRANSPARENT alone does not hand mouse input to a different
        // process; disabled windows are skipped by the system hit test and
        // still compose normally, so the padding/shadow never eats a click.
        unsafe { EnableWindow(self.hwnd, !enabled) };
        self.click_through = enabled;
    }

    unsafe fn ensure_window(&mut self, monitor: HMONITOR, font: &Path, interactive: bool, host_w: f64, host_h: f64) -> Result<()> {
        let mut info = MONITORINFO {
            cbSize: std::mem::size_of::<MONITORINFO>() as u32,
            ..Default::default()
        };
        let _ = GetMonitorInfoW(monitor, &mut info);
        let work = info.rcWork;
        let dpi_x = 96u32;
        let mut d_x = dpi_x;
        let mut d_y = dpi_x;
        let _ = GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &mut d_x, &mut d_y);
        let dpi = d_x.max(96) as f32;
        self.dpi = dpi;
        let scale = dpi as f64 / 96.;
        let width = (host_w * scale).round() as i32;
        let height = (host_h * scale).round() as i32;
        let x = work.left + (work.right - work.left - width) / 2;
        // The settled card top stays exactly on the work-area top edge; the
        // host extends above it for shadow and entry travel.
        let y = work.top - (CARD_TOP * scale).round() as i32;

        if self.hwnd == HWND::default() {
            let instance = GetModuleHandleW(None)?;
            let class = w!("DotIsle.TopPopup.v512");
            let wc = WNDCLASSW {
                lpfnWndProc: Some(proc),
                hInstance: instance.into(),
                lpszClassName: class,
                hCursor: LoadCursorW(None, IDC_ARROW)?,
                ..Default::default()
            };
            RegisterClassW(&wc);
            self.hwnd = CreateWindowExW(
                WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP | WS_EX_TRANSPARENT,
                class,
                w!("点屿 · 顶部弹窗"),
                WS_POPUP,
                x,
                y,
                width,
                height,
                None,
                None,
                Some(instance.into()),
                None,
            )?;
        }

        let style = GetWindowLongW(self.hwnd, GWL_EXSTYLE) as u32;
        let next_style = if interactive {
            style & !WS_EX_TRANSPARENT.0
        } else {
            style | WS_EX_TRANSPARENT.0
        };
        if style != next_style {
            SetWindowLongW(self.hwnd, GWL_EXSTYLE, next_style as i32);
        }
        self.click_through = !interactive;

        // No window region: a card-sized region would clip the handoff shadow
        // and the entry travel. WM_NCHITTEST (below) passes everything outside
        // the painted card and its rounded corners through to the desktop.
        let _ = SetWindowRgn(self.hwnd, None, false);
        if !interactive {
            clear_hit_rect();
        }

        SetWindowPos(self.hwnd, Some(HWND_TOPMOST), x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW)?;

        if !self.renderer.as_ref().is_some_and(|r| r.width == width as u32 && r.height == height as u32 && (r.dpi - dpi).abs() < 0.01) {
            self.renderer = None;
            self.renderer = Some(Renderer::new(self.hwnd, width as u32, height as u32, dpi, font)?);
            if let Some(r) = &mut self.renderer {
                r.set_material_theme(&self.theme)?;
            }
        }
        Ok(())
    }

    pub unsafe fn show_notice(
        &mut self,
        notice: Notice,
        todo: Option<String>,
        monitor: HMONITOR,
        font: &Path,
        animate: bool,
        theme: MaterialTheme,
    ) -> Result<()> {
        let work_w = monitor_work_width(monitor);
        let provisional = plan_card(work_w, crate::banner::NOTICE_WIDTH, 80.);
        self.ensure_window(monitor, font, true, provisional.host_w, provisional.host_h)?;
        self.set_theme(theme)?;
        if let Some(r) = &mut self.renderer {
            r.set_notice_images(&notice);
        }
        let h = self
            .renderer
            .as_mut()
            .and_then(|r| r.notification_height(&notice, provisional.card.w).ok())
            .unwrap_or(80.)
            .clamp(64., 98.);
        let plan = plan_card(work_w, crate::banner::NOTICE_WIDTH, h);
        self.ensure_window(monitor, font, true, plan.host_w, plan.host_h)?;
        self.content = Some(Content::Notice {
            notice,
            todo,
            rect: plan.card,
            radius: 24.,
        });
        set_hit_rect(plan.card, self.dpi as f64 / 96.);
        self.start_motion(animate, 7000);
        let _ = self.tick()?;
        Ok(())
    }

    pub unsafe fn show_alert(
        &mut self,
        alert: Alert,
        monitor: HMONITOR,
        font: &Path,
        animate: bool,
        theme: MaterialTheme,
    ) -> Result<()> {
        let work_w = monitor_work_width(monitor);
        // Fit the alert exactly as designed: the previous 112 DIP clamp cut the
        // 162 DIP hydration card (and quota cards above 112) instead of sizing
        // the host around them.
        let plan = plan_card(work_w, alert.width, alert.height);
        let hold_ms = (alert.hold.max(2.) * 1000.) as u64;
        self.ensure_window(monitor, font, true, plan.host_w, plan.host_h)?;
        self.set_theme(theme)?;
        self.content = Some(Content::Alert {
            alert,
            rect: plan.card,
            radius: plan.radius,
        });
        set_hit_rect(plan.card, self.dpi as f64 / 96.);
        self.start_motion(animate, hold_ms);
        let _ = self.tick()?;
        Ok(())
    }

    pub unsafe fn show_osd(
        &mut self,
        notice: Notice,
        monitor: HMONITOR,
        font: &Path,
        animate: bool,
        theme: MaterialTheme,
    ) -> Result<()> {
        let work_w = monitor_work_width(monitor);
        let plan = plan_card(work_w, 220., 44.);
        self.ensure_window(monitor, font, false, plan.host_w, plan.host_h)?;
        self.set_theme(theme)?;
        self.content = Some(Content::Osd {
            notice,
            rect: plan.card,
            radius: 22.,
        });
        self.start_motion(animate, 1600);
        let _ = self.tick()?;
        Ok(())
    }

    fn start_motion(&mut self, animate: bool, hold_ms: u64) {
        let now = Instant::now();
        self.animate = animate;
        self.target = 1.;
        self.last_tick = now;
        self.until = now + Duration::from_millis(hold_ms);
        self.dirty = true;
        self.was_left = unsafe { GetAsyncKeyState(VK_LBUTTON.0 as i32) < 0 };
    }

    /// 将剪贴板复制的真实结果同步到顶部弹窗提示，避免失败时误报成功。
    pub fn set_copy_feedback(&mut self, ok: bool, detail: String) {
        if let Some(Content::Alert { alert, .. }) = self.content.as_mut() {
            alert.detail = if ok { "验证码已写入剪贴板".into() } else { detail };
            self.until = Instant::now() + Duration::from_millis(if ok { 1600 } else { 2400 });
            self.dirty = true;
        }
    }

    pub unsafe fn set_theme(&mut self, theme: MaterialTheme) -> Result<()> {
        if self.theme != theme {
            if let Some(r) = &mut self.renderer {
                r.set_material_theme(&theme)?;
            }
            self.theme = theme;
            self.dirty = true;
        }
        Ok(())
    }

    fn popup_surface(&self) -> crate::surface::Surface {
        crate::surface::Surface::expanded(self.theme.material, self.theme.cover_background)
            .with_high_contrast(self.theme.high_contrast)
    }

    /// Animate the current content out. Used by the app after a hydration
    /// record succeeds; failures leave the card in place.
    pub fn dismiss(&mut self) {
        if self.content.is_some() {
            self.target = 0.;
            self.until = Instant::now();
            self.dirty = true;
        }
    }

    pub fn test_snapshot(&self) -> Option<TestSnapshot> {
        let content = self.content.as_ref()?;
        let card = content.rect();
        let (notice, alert_key, water, wellness) = match content {
            Content::Notice { .. } => (true, None, None, None),
            Content::Osd { .. } => (false, None, None, None),
            Content::Alert { alert, .. } => (
                false,
                Some(alert.key.clone()),
                alert.hydration.is_some().then(|| WaterLayout::in_card(card)).flatten(),
                matches!(alert.icon.as_str(), "WaterReminder" | "StandReminder")
                    .then(|| WellnessLayout::in_card(card))
                    .flatten(),
            ),
        };
        Some(TestSnapshot {
            hwnd: self.hwnd.0 as isize,
            card,
            radius: content.radius(),
            dpi: self.dpi,
            opacity: self.opacity,
            high_contrast: self.popup_surface().high_contrast,
            notice,
            alert_key,
            water,
            wellness,
            wm_down: WM_DOWN_COUNT.load(Ordering::Relaxed),
        })
    }

    pub unsafe fn clear(&mut self) {
        self.content = None;
        self.set_click_through(true);
        clear_hit_rect();
        self.opacity = 0.;
        self.alpha_vel = 0.;
        self.motion = 0.;
        self.motion_vel = 0.;
        self.target = 0.;
        self.dirty = false;
        self.idle = Instant::now();
        if self.hwnd != HWND::default() {
            let _ = ShowWindow(self.hwnd, SW_HIDE);
        }
    }

    pub fn refresh_source_icon(&mut self, icons: &mut crate::app_icon::Cache) {
        self.dirty |= match &mut self.content {
            Some(Content::Notice { notice, .. }) => self.renderer.as_mut()
                .is_some_and(|renderer| renderer.refresh_notification_icon(notice, icons)),
            Some(Content::Alert { alert, .. }) => alert.refresh_source_icon(icons, self.dpi as u32),
            _ => false,
        };
    }

    pub unsafe fn tick(&mut self) -> Result<Option<Event>> {
        if self.content.is_none() {
            if self.renderer.is_some() && self.idle.elapsed() >= Duration::from_secs(30) {
                self.renderer = None;
                self.theme.cover = None;
            }
            return Ok(None);
        }

        let mut emitted = None;
        let interactive = self.content.as_ref().is_some_and(Content::interactive);
        let now = Instant::now();
        let dt = now.duration_since(self.last_tick).as_secs_f64().clamp(0., 0.05);
        self.last_tick = now;

        if !interactive || self.target <= 0. {
            // OSD shells and cards that are animating out never take input.
            self.set_click_through(true);
        }
        if interactive && self.target > 0. {
            let mut pt = POINT::default();
            let _ = GetCursorPos(&mut pt);
            let mut local = pt;
            let _ = ScreenToClient(self.hwnd, &mut local);
            let scale = (self.dpi as f64 / 96.).max(1.);
            let lx = local.x as f64 / scale;
            let ly = local.y as f64 / scale;
            let mut rect = self.content.as_ref().map_or(Rect::default(), Content::rect);
            // Input follows the card's painted position for the whole entry.
            if self.animate {
                rect.y -= 14. * (1. - self.motion);
            }
            let radius = self.content.as_ref().map_or(0., Content::radius);
            // WS_EX_TRANSPARENT is the only cross-process pass-through; keep it
            // on unless the pointer is over the painted rounded card.
            self.set_click_through(!rounded_contains(rect, radius, lx, ly));
            let hovered = rect.contains(lx, ly);
            if hovered {
                self.until = now + Duration::from_secs(1);
            }
            let left = GetAsyncKeyState(VK_LBUTTON.0 as i32) < 0;
            let clicked = left && !self.was_left && hovered;
            self.was_left = left;

            if clicked {
                match self.content.as_mut() {
                    Some(Content::Notice { notice, todo, rect, .. }) => {
                        let close = Rect::new(rect.x + rect.w - 32., rect.y + 6., 26., 26.);
                        if !close.contains(lx, ly) {
                            emitted = Some(Event::ClickNotice(notice.clone(), todo.clone()));
                        }
                        self.target = 0.;
                    }
                    Some(Content::Alert { alert, .. }) => match alert_action(alert, rect, lx, ly) {
                        Some(AlertAction::Copy(code)) => {
                            emitted = Some(Event::CopyCode(code));
                            self.until = now + Duration::from_millis(1800);
                            self.dirty = true;
                        }
                        Some(AlertAction::RecordHydration) => {
                            emitted = Some(Event::RecordHydration);
                            self.until = now + Duration::from_millis(1800);
                            self.dirty = true;
                        }
                        Some(AlertAction::Dismiss) => self.target = 0.,
                        // Hydration body and wellness body clicks are inert, so
                        // a card that looks unclickable does not silently
                        // dismiss or copy.
                        None => {}
                    },
                    _ => {}
                }
            }
        }

        if now >= self.until && self.target > 0. {
            self.target = 0.;
        }
        let (next_a, next_m) = if self.animate {
            let step = |val: &mut f64, vel: &mut f64, target: f64, w: f64, z: f64| {
                if dt <= 0. {
                    return;
                }
                let d = *val - target;
                if z < 1. {
                    let wd = w * (1. - z * z).sqrt();
                    let b = (*vel + z * w * d) / wd;
                    let e = (-z * w * dt).exp();
                    let (s, c) = (wd * dt).sin_cos();
                    let env = d * c + b * s;
                    *val = target + e * env;
                    *vel = e * (-z * w * env + wd * (b * c - d * s));
                } else {
                    let b = *vel + w * d;
                    let e = (-w * dt).exp();
                    *val = target + (d + b * dt) * e;
                    *vel = (*vel - w * b * dt) * e;
                }
            };
            let (mw, mz) = if self.target > 0. { (21.0, 0.78) } else { (25.0, 0.95) };
            let (aw, az) = if self.target > 0. { (24.0, 1.0) } else { (28.0, 1.0) };
            let (mut a, mut av, mut m, mut mv) = (self.opacity, self.alpha_vel, self.motion, self.motion_vel);
            step(&mut a, &mut av, self.target, aw, az);
            step(&mut m, &mut mv, self.target, mw, mz);
            self.alpha_vel = av;
            self.motion_vel = mv;
            (a.clamp(0., 1.), m)
        } else {
            self.alpha_vel = 0.;
            self.motion_vel = 0.;
            (self.target, self.target)
        };
        let settled = (next_a - self.target).abs() < 0.002
            && self.alpha_vel.abs() < 0.02
            && (next_m - self.target).abs() < 0.002
            && self.motion_vel.abs() < 0.02;

        if (next_a - self.opacity).abs() > 0.0001 || (next_m - self.motion).abs() > 0.0001 || self.dirty {
            self.opacity = next_a;
            self.motion = next_m;
            self.dirty = false;
            let surface = self.popup_surface();
            if let (Some(renderer), Some(content)) = (&mut self.renderer, &self.content) {
                let mut r = content.rect();
                if self.animate {
                    r.y -= 14. * (1. - next_m);
                }
                set_hit_rect(r, self.dpi as f64 / 96.);
                match content {
                    Content::Notice { notice, radius, .. } => {
                        renderer.render_top_popup(Some(notice), None, None, r, *radius, next_a, surface, true)?;
                    }
                    Content::Alert { alert, radius, .. } => {
                        renderer.render_top_popup(None, Some(alert), None, r, *radius, next_a, surface, true)?;
                    }
                    Content::Osd { notice, radius, .. } => {
                        renderer.render_top_popup(None, None, Some(notice), r, *radius, next_a, surface, true)?;
                    }
                }
            }
        }
        if settled {
            self.opacity = self.target;
            self.motion = self.target;
            if self.target == 0. {
                self.clear();
            }
        }
        Ok(emitted)
    }
}

impl Drop for Overlay {
    fn drop(&mut self) {
        self.renderer = None;
        if self.hwnd != HWND::default() {
            unsafe {
                let _ = DestroyWindow(self.hwnd);
            }
        }
    }
}

unsafe extern "system" fn proc(hwnd: HWND, message: u32, w: WPARAM, l: LPARAM) -> LRESULT {
    match message {
        WM_NCHITTEST => {
            // WM_NCHITTEST carries screen coordinates; HIT_RECT is stored in
            // client pixels for the renderer's actual card.
            let mut point = POINT {
                x: (l.0 as u32 & 0xffff) as u16 as i16 as i32,
                y: ((l.0 as u32 >> 16) & 0xffff) as u16 as i16 as i32,
            };
            let _ = ScreenToClient(hwnd, &mut point);
            if hit_test_client(point.x, point.y) {
                LRESULT(HTCLIENT as isize)
            } else {
                // Shadow padding and transparent margins never eat a click.
                LRESULT(HTTRANSPARENT as isize)
            }
        }
        WM_LBUTTONDOWN => {
            WM_DOWN_COUNT.fetch_add(1, Ordering::Relaxed);
            DefWindowProcW(hwnd, message, w, l)
        }
        WM_MOUSEACTIVATE => LRESULT(MA_NOACTIVATE as isize),
        WM_ERASEBKGND => LRESULT(1),
        _ => DefWindowProcW(hwnd, message, w, l),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::reminder_plugins::{Hydration, Kind};

    #[test]
    fn host_plan_keeps_every_tall_alert_and_its_shadow_padding() {
        for height in [124., 124., 80., 80., 80., 64., 70., 44.] {
            let plan = plan_card(696., 440., height);
            assert_eq!(plan.card.h, height, "alert height must not be clamped");
            assert_eq!(plan.card.w, 440.);
            assert_eq!((plan.card.x, plan.card.y), (CARD_PAD_X, CARD_TOP));
            assert!((plan.host_w - (plan.card.w + CARD_PAD_X * 2.)).abs() < 0.001);
            assert!(
                (plan.host_h - (CARD_TOP + height + CARD_PAD_BOTTOM)).abs() < 0.001,
                "host must carry the 14 DIP entry travel and 70 DIP shadow"
            );
        }
        // Compact cards keep their rounded capsule radius instead of shrinking.
        assert_eq!(plan_card(696., 440., 64.).radius, 28.);
        assert_eq!(plan_card(696., 240., 44.).radius, 22.);
    }

    #[test]
    fn hydration_layout_fits_single_primary_button_in_standard_card() {
        let alert = Alert::wellness(Kind::Water).with_hydration(Hydration {
            goal_ml: 2000,
            serving_ml: 250,
            drank_ml: 750,
        });
        assert_eq!(alert.height, 92.);
        let plan = plan_card(696., alert.width, alert.height);
        let g = WaterLayout::in_card(plan.card).expect("hydration layout");
        assert_eq!((g.later.w, g.later.h), (0., 0.));
        assert_eq!(g.record.x + g.record.w, plan.card.x + plan.card.w - 18.);
        assert!(g.record.y >= plan.card.y + 18. && g.record.y + g.record.h + 18. <= plan.card.y + plan.card.h);
    }

    #[test]
    fn hydration_and_wellness_click_targets_are_explicit() {
        let water = Alert::wellness(Kind::Water).with_hydration(Hydration {
            goal_ml: 2000,
            serving_ml: 250,
            drank_ml: 750,
        });
        let water_card = plan_card(696., water.width, water.height).card;
        let g = WaterLayout::in_card(water_card).unwrap();
        assert_eq!(
            alert_action(&water, water_card, g.record.x + 2., g.record.y + 2.),
            Some(AlertAction::RecordHydration)
        );
        // Body clicks must not dismiss; the card is not a hidden hit target.
        assert_eq!(alert_action(&water, water_card, water_card.x + 4., water_card.y + 4.), None);

        let stand = Alert::wellness(Kind::Stand);
        assert_eq!(stand.height, 92.);
        let stand_card = plan_card(696., stand.width, stand.height).card;
        let w = WellnessLayout::in_card(stand_card).unwrap();
        assert_eq!(
            alert_action(&stand, stand_card, w.dismiss.x + 2., w.dismiss.y + 2.),
            Some(AlertAction::Dismiss)
        );
        assert_eq!(alert_action(&stand, stand_card, stand_card.x + 4., stand_card.y + 4.), None);

        let otp = Alert::verification("sms", "短信", "582914".into());
        let otp_card = plan_card(696., otp.width, otp.height).card;
        assert!(matches!(
            alert_action(&otp, otp_card, otp_card.x + 10., otp_card.y + 10.),
            Some(AlertAction::Copy(code)) if code == "582914"
        ));
        let plain = Alert::device("d", "Headphones", "耳机", true, Some(80), false);
        let plain_card = plan_card(696., plain.width, plain.height).card;
        assert_eq!(
            alert_action(&plain, plain_card, plain_card.x + 10., plain_card.y + 10.),
            Some(AlertAction::Dismiss)
        );
    }

    #[test]
    fn top_popup_host_surface_carries_the_high_contrast_setting() {
        let mut overlay = Overlay::new();
        assert!(!overlay.popup_surface().high_contrast);
        let mut theme = MaterialTheme::new(Material::SmokedCrystal, false);
        theme.high_contrast = true;
        unsafe { overlay.set_theme(theme).unwrap() };
        assert!(overlay.popup_surface().high_contrast);
        assert!(!overlay.popup_surface().popup_shell());
    }
}
