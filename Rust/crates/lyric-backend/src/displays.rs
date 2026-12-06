//! Active Windows displays in virtual-desktop physical pixels.
use std::{
    cell::RefCell,
    time::{Duration, Instant},
};
use windows::{
    core::{BOOL, PCWSTR},
    Win32::{
        Foundation::{LPARAM, RECT},
        Graphics::Gdi::{
            EnumDisplayDevicesW, EnumDisplayMonitors, GetMonitorInfoW, DISPLAY_DEVICEW,
            DISPLAY_DEVICE_ACTIVE, HDC, HMONITOR, MONITORINFOEXW,
        },
        UI::HiDpi::{GetDpiForMonitor, MDT_EFFECTIVE_DPI},
    },
};

#[derive(Clone, Debug, PartialEq)]
pub struct Display {
    pub handle: HMONITOR,
    pub id: String,
    pub device: String,
    pub primary: bool,
    pub bounds: RECT,
    pub work: RECT,
    pub dpi: u32,
}

fn wide_string(wide: &[u16]) -> String {
    let len = wide.iter().position(|&c| c == 0).unwrap_or(wide.len());
    String::from_utf16_lossy(&wide[..len])
}

pub fn monitor_dpi(handle: HMONITOR) -> Option<u32> {
    let (mut x, mut y) = (0, 0);
    unsafe { GetDpiForMonitor(handle, MDT_EFFECTIVE_DPI, &mut x, &mut y) }.ok()?;
    (x != 0).then_some(x)
}

/// The monitor interface path identifies the physical target across desktop
/// rearrangements and changes to the GDI display number. A virtual driver may
/// expose no interface path. In that case require its GDI name AND geometry,
/// so a reassigned display number alone cannot move a widget to another screen.
fn display_id(device: &[u16], name: &str, bounds: RECT) -> String {
    const EDD_GET_DEVICE_INTERFACE_NAME: u32 = 1;
    let mut index = 0;
    loop {
        let mut child = DISPLAY_DEVICEW {
            cb: std::mem::size_of::<DISPLAY_DEVICEW>() as u32,
            ..Default::default()
        };
        if !unsafe {
            EnumDisplayDevicesW(
                PCWSTR(device.as_ptr()),
                index,
                &mut child,
                EDD_GET_DEVICE_INTERFACE_NAME,
            )
        }
        .as_bool()
        {
            break;
        }
        if child.StateFlags & DISPLAY_DEVICE_ACTIVE != DISPLAY_DEVICE_ACTIVE {
            index += 1;
            continue;
        }
        let path = wide_string(&child.DeviceID);
        if !path.is_empty() {
            return path;
        }
        index += 1;
    }
    format!(
        "{name}@{},{}:{}x{}",
        bounds.left,
        bounds.top,
        bounds.right - bounds.left,
        bounds.bottom - bounds.top
    )
}

unsafe extern "system" fn collect(handle: HMONITOR, _: HDC, _: *mut RECT, data: LPARAM) -> BOOL {
    let mut info = MONITORINFOEXW::default();
    info.monitorInfo.cbSize = std::mem::size_of::<MONITORINFOEXW>() as u32;
    if unsafe { GetMonitorInfoW(handle, &mut info.monitorInfo) }.as_bool() {
        let bounds = info.monitorInfo.rcMonitor;
        let work = info.monitorInfo.rcWork;
        let device = wide_string(&info.szDevice);
        if !device.is_empty() && work.right > work.left && work.bottom > work.top {
            let id = display_id(&info.szDevice, &device, bounds);
            let displays = unsafe { &mut *(data.0 as *mut Vec<Display>) };
            displays.push(Display {
                handle,
                id,
                device,
                primary: info.monitorInfo.dwFlags & 1 != 0,
                bounds,
                work,
                dpi: monitor_dpi(handle).unwrap_or(96),
            });
        }
    }
    true.into()
}

thread_local! {
    static CACHE: RefCell<Option<(Instant, Vec<Display>)>> = const { RefCell::new(None) };
}

pub fn invalidate() {
    CACHE.with_borrow_mut(|cached| *cached = None);
}

/// Both consumers run on per-monitor-DPI-aware window threads. Cache expensive
/// interface lookups between frames and refresh after a topology notification.
pub fn with_displays<T>(read: impl FnOnce(&[Display]) -> T) -> T {
    CACHE.with_borrow_mut(|cached| {
        if cached
            .as_ref()
            .is_none_or(|(at, _)| at.elapsed() >= Duration::from_secs(1))
        {
            let mut list: Vec<Display> = Vec::new();
            unsafe {
                let _ = EnumDisplayMonitors(
                    None,
                    None,
                    Some(collect),
                    LPARAM((&mut list as *mut Vec<Display>) as isize),
                );
            }
            list.sort_by(|a, b| (!a.primary, &a.device).cmp(&(!b.primary, &b.device)));
            *cached = Some((Instant::now(), list));
        }
        read(&cached.as_ref().unwrap().1)
    })
}

pub fn resolve<'a>(displays: &'a [Display], preferred: &str) -> Option<&'a Display> {
    let preferred = preferred.trim();
    displays
        .iter()
        .find(|d| d.id.eq_ignore_ascii_case(preferred) || d.device.eq_ignore_ascii_case(preferred))
        .or_else(|| displays.iter().find(|d| d.primary))
        .or_else(|| displays.first())
}
