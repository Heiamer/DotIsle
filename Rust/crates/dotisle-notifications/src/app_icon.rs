// Use the Windows Shell registration for desktop applications whose WinRT
// logo stream is unavailable. Work stays off the rendering thread.

// A bundled recognizable fallback also covers missing Shell registrations.
pub fn wechat_icon()->Vec<u8>{
 static ICON:std::sync::OnceLock<Vec<u8>>=std::sync::OnceLock::new();ICON.get_or_init(||{
  let ellipse=|x:f32,y:f32,cx:f32,cy:f32,rx:f32,ry:f32|((x-cx)/rx).powi(2)+((y-cy)/ry).powi(2)<=1.;
  let pixels=image::RgbaImage::from_fn(256,256,|x,y|{
   let (x,y)=((x as f32+0.5)/4.,(y as f32+0.5)/4.);let green=[7,193,96,255];let white=[255,255,255,255];
   let dx=(x-32.).abs()-22.;let dy=(y-32.).abs()-22.;if dx.max(0.).powi(2)+dy.max(0.).powi(2)>100.{return image::Rgba([0,0,0,0])}
   let mut color=green;
   if ellipse(x,y,25.,26.,18.,14.)||(y>35.&&y<43.&&x>12.&&x<24.&&(x+y)<56.){color=white;}
   if ellipse(x,y,20.,23.,2.,2.)||ellipse(x,y,31.,23.,2.,2.){color=green;}
   if ellipse(x,y,42.,40.,16.,13.){color=green;}
   if ellipse(x,y,42.,40.,14.5,11.5)||(y>47.&&y<53.&&x>44.&&x<52.&&(x-y)>-2.){color=white;}
   if ellipse(x,y,37.,37.,1.7,1.7)||ellipse(x,y,47.,37.,1.7,1.7){color=green;}
   image::Rgba(color)
  });let small=image::imageops::resize(&pixels,64,64,image::imageops::FilterType::Lanczos3);let mut out=std::io::Cursor::new(vec![]);let _=image::DynamicImage::ImageRgba8(small).write_to(&mut out,image::ImageFormat::Png);out.into_inner()
 }).clone()
}

use std::path::{Component, Path, Prefix};

#[derive(Debug, PartialEq, Eq)]
enum Source<'a> {
    Program(&'a Path),
    AppId(&'a str),
}

fn source(id: &str) -> Option<Source<'_>> {
    let id = id.trim();
    if id.is_empty() || id.len() > 4096 || id.chars().any(char::is_control) {
        return None;
    }
    let path = Path::new(id);
    let mut parts = path.components();
    let invalid = [':', '"', '<', '>', '|', '*', '?'];
    if matches!(parts.next(), Some(Component::Prefix(p)) if matches!(p.kind(), Prefix::Disk(_))) {
        let executable = path.extension().is_some_and(|ext| ext.eq_ignore_ascii_case("exe") || ext.eq_ignore_ascii_case("lnk"));
        return (executable && parts.next() == Some(Component::RootDir)
            && parts.all(|part| matches!(part, Component::Normal(name) if !name.to_string_lossy().contains(invalid))))
            .then_some(Source::Program(path));
    }
    // Some registered desktop IDs begin with a Known Folder GUID.
    if let Some(id) = id.strip_prefix('{') {
        let (guid, tail) = id.split_once("}\\")?;
        if guid.len() != 36 || !guid.bytes().all(|c| c.is_ascii_hexdigit() || c == b'-')
            || tail.is_empty() || tail.contains(invalid)
            || !Path::new(tail).components().all(|part| matches!(part, Component::Normal(_))) {
            return None;
        }
    } else if id.contains(invalid) || id.contains(['/', '\\', '{', '}']) {
        return None;
    }
    Some(Source::AppId(id))
}

pub fn shell_icon(id: &str, pixels: u32) -> Option<Vec<u8>> {
    let path = match source(id)? {
        Source::Program(path) => {
            if !path.is_file() { return None; }
            path.to_string_lossy().into_owned()
        }
        Source::AppId(id) => format!("shell:AppsFolder\\{id}"),
    };
    let bitmap = dotisle_shell_icon::shell_icon(std::ffi::OsStr::new(&path), pixels)?;
    let mut bitmap = image::DynamicImage::ImageRgba8(bitmap);
    if bitmap.width().max(bitmap.height()) > pixels {
        bitmap = bitmap.thumbnail(pixels, pixels);
    }
    let mut output = std::io::Cursor::new(Vec::new());
    bitmap.write_to(&mut output, image::ImageFormat::Png).ok()?;
    Some(output.into_inner())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn notification_source_accepts_executables_shortcuts_and_exact_app_ids() {
        for path in [r"C:\Windows\explorer.exe", r"D:\Apps\My Editor.lnk"] {
            assert_eq!(source(path), Some(Source::Program(Path::new(path))));
        }
        for id in ["Microsoft.WindowsCalculator_8wekyb3d8bbwe!App", "com.bytedance.Feishu", r"{7C5A40EF-A0FB-4BFC-874A-C0F2E0B9FA8E}\Some App\app.exe"] {
            assert_eq!(source(id), Some(Source::AppId(id)));
        }
        for id in ["", "  ", "https://example.test/a.exe", r"\\server\share\app.exe", r"C:\app.exe:stream", r"C:\path\other.txt", r"C:\foo\..\app.exe", "bad\0id"] {
            assert_eq!(source(id), None, "{id:?}");
        }
    }

    #[test]
    fn explorer_icon_contains_real_shell_pixels_and_missing_identity_falls_back() {
        use windows::Win32::System::Com::{CoInitializeEx, CoUninitialize, COINIT_APARTMENTTHREADED};
        std::thread::spawn(|| {
            unsafe { CoInitializeEx(None, COINIT_APARTMENTTHREADED).ok().unwrap(); }
            let path = Path::new(&std::env::var_os("SystemRoot").unwrap()).join("explorer.exe");
            let icon = shell_icon(path.to_str().unwrap(), 128).unwrap();
            let bitmap = image::load_from_memory(&icon).unwrap().into_rgba8();
            assert!(bitmap.width() >= 64 && bitmap.width() <= 128);
            assert!(bitmap.pixels().any(|p| p[3] > 0 && p[0] > 180 && p[1] > 120 && p[2] < 120));
            assert!(shell_icon("", 64).is_none());
            assert!(shell_icon("DotIsle.Test.MissingApp_0000000000000!App", 64).is_none());
            unsafe { CoUninitialize(); }
        }).join().unwrap();
    }
}
