//! Windows Shell image extraction shared by desktop widgets and notifications.
use std::{ffi::OsStr, os::windows::ffi::OsStrExt, path::PathBuf};
use windows::{
    core::{PCWSTR, PWSTR},
    Win32::{
        Foundation::{CloseHandle, SIZE},
        Graphics::Gdi::*,
        System::{
            Diagnostics::ToolHelp::{
                CreateToolhelp32Snapshot, Process32FirstW, Process32NextW, PROCESSENTRY32W,
                TH32CS_SNAPPROCESS,
            },
            Threading::{
                OpenProcess, QueryFullProcessImageNameW, PROCESS_NAME_WIN32,
                PROCESS_QUERY_LIMITED_INFORMATION,
            },
        },
        UI::Shell::*,
    },
};

/// The caller must have initialized COM on the current thread. The parsing name
/// may be a filesystem path or a Shell namespace item.
pub fn shell_icon(parsing_name: &OsStr, pixels: u32) -> Option<image::RgbaImage> {
    if !(1..=256).contains(&pixels) {
        return None;
    }
    let mut path: Vec<_> = parsing_name.encode_wide().collect();
    if path.contains(&0) {
        return None;
    }
    path.push(0);
    unsafe {
        let factory: IShellItemImageFactory =
            SHCreateItemFromParsingName(PCWSTR(path.as_ptr()), None).ok()?;
        let size = pixels as i32;
        let bitmap = factory
            .GetImage(
                SIZE { cx: size, cy: size },
                SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK,
            )
            .ok()?;
        let result = bitmap_rgba(bitmap);
        let _ = DeleteObject(bitmap.into());
        result
    }
}

/// Resolve a bare process image name (e.g. `cloudmusic.exe`) to its full path by
/// walking the live process list. Media sessions often expose only the exe name,
/// which the Shell cannot parse as a program path or an AppsFolder AUMID.
pub fn process_image_path(exe_name: &OsStr) -> Option<PathBuf> {
    let name = exe_name.to_string_lossy();
    let lowered = name.to_ascii_lowercase();
    if !lowered.ends_with(".exe")
        || name.contains(['\\', '/'])
        || name.len() > 260
        || name.is_empty()
    {
        return None;
    }
    unsafe {
        let snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0).ok()?;
        let mut entry = PROCESSENTRY32W {
            dwSize: std::mem::size_of::<PROCESSENTRY32W>() as u32,
            ..Default::default()
        };
        let mut pid = None;
        if Process32FirstW(snapshot, &mut entry).is_ok() {
            loop {
                let end = entry
                    .szExeFile
                    .iter()
                    .position(|unit| *unit == 0)
                    .unwrap_or(entry.szExeFile.len());
                let candidate = String::from_utf16_lossy(&entry.szExeFile[..end]);
                if candidate.eq_ignore_ascii_case(&name) {
                    pid = Some(entry.th32ProcessID);
                    break;
                }
                if Process32NextW(snapshot, &mut entry).is_err() {
                    break;
                }
            }
        }
        let _ = CloseHandle(snapshot);
        let pid = pid?;
        let process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid).ok()?;
        let mut buffer = vec![0u16; 32_768];
        let mut size = buffer.len() as u32;
        let resolved = QueryFullProcessImageNameW(
            process,
            PROCESS_NAME_WIN32,
            PWSTR(buffer.as_mut_ptr()),
            &mut size,
        );
        let _ = CloseHandle(process);
        resolved.ok()?;
        if size == 0 {
            return None;
        }
        let path = String::from_utf16_lossy(&buffer[..size as usize]);
        (!path.is_empty()).then(|| PathBuf::from(path))
    }
}

unsafe fn bitmap_rgba(bitmap: HBITMAP) -> Option<image::RgbaImage> {
    let mut info = BITMAP::default();
    if GetObjectW(
        bitmap.into(),
        std::mem::size_of::<BITMAP>() as i32,
        Some((&mut info as *mut BITMAP).cast()),
    ) == 0
    {
        return None;
    }
    let width = info.bmWidth;
    let height = info.bmHeight.checked_abs()?;
    if !(1..=1024).contains(&width) || !(1..=1024).contains(&height) {
        return None;
    }
    let mut header = BITMAPINFO::default();
    header.bmiHeader = BITMAPINFOHEADER {
        biSize: std::mem::size_of::<BITMAPINFOHEADER>() as u32,
        biWidth: width,
        biHeight: -height,
        biPlanes: 1,
        biBitCount: 32,
        biCompression: BI_RGB.0,
        ..Default::default()
    };
    let mut pixels = vec![0u8; (width * height * 4) as usize];
    let dc = GetDC(None);
    if dc.is_invalid() {
        return None;
    }
    let rows = GetDIBits(
        dc,
        bitmap,
        0,
        height as u32,
        Some(pixels.as_mut_ptr().cast()),
        &mut header,
        DIB_RGB_COLORS,
    );
    let _ = ReleaseDC(None, dc);
    if rows != height {
        return None;
    }

    let has_alpha = pixels.chunks_exact(4).any(|pixel| pixel[3] != 0);
    for pixel in pixels.chunks_exact_mut(4) {
        pixel.swap(0, 2);
        if !has_alpha {
            pixel[3] = 255;
        } else if pixel[3] != 0 {
            let alpha = pixel[3] as u32;
            for channel in &mut pixel[..3] {
                *channel = ((*channel as u32 * 255 + alpha / 2) / alpha).min(255) as u8;
            }
        }
    }
    image::RgbaImage::from_raw(width as u32, height as u32, pixels)
}
