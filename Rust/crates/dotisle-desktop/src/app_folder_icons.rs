use std::{
    cell::RefCell,
    collections::HashMap,
    fs,
    path::{Path, PathBuf},
    sync::{mpsc, Arc},
    thread::{self, JoinHandle},
    time::{Duration, Instant, SystemTime},
};
use vello::peniko::{Blob, ImageAlphaType, ImageData, ImageFormat};
use windows::Win32::{
    System::Com::{CoInitializeEx, CoUninitialize, COINIT_APARTMENTTHREADED},
    UI::WindowsAndMessaging::{DispatchMessageW, PeekMessageW, MSG, PM_REMOVE},
};

const MAX_ENTRIES: usize = 384;
const RECHECK_INTERVAL: Duration = Duration::from_secs(3);
const MAX_IMAGE_BYTES: u64 = 16 * 1024 * 1024;

#[derive(Clone, PartialEq, Eq, Hash)]
struct Key {
    path: String,
    pixels: u32,
    explicit: bool,
}

#[derive(PartialEq, Eq, Clone)]
struct FileStamp {
    path: PathBuf,
    modified: Option<SystemTime>,
    bytes: u64,
}

struct Request {
    key: Key,
    previous: Option<Option<FileStamp>>,
}

struct Result {
    key: Key,
    stamp: Option<FileStamp>,
    // None means the cached image (or cached failure) is still current.
    update: Option<Option<ImageData>>,
}

struct Cached {
    stamp: Option<Option<FileStamp>>,
    image: Option<ImageData>,
    pending: bool,
    next_check: Instant,
    last_used: Instant,
}

struct Worker {
    send: mpsc::SyncSender<Request>,
    results: mpsc::Receiver<Result>,
    join: JoinHandle<()>,
}

// Owned by the desktop host, so the Shell thread finishes before the DLL can unload.
pub(crate) struct AppFolderIcons {
    worker: RefCell<Option<Worker>>,
    cache: RefCell<HashMap<Key, Cached>>,
    wake: fn(),
}

impl AppFolderIcons {
    pub fn new(wake: fn()) -> Self {
        Self {
            worker: RefCell::new(None),
            cache: RefCell::new(HashMap::new()),
            wake,
        }
    }

    pub fn poll(&self) -> bool {
        let worker = self.worker.borrow();
        let Some(worker) = worker.as_ref() else {
            return false;
        };
        let mut cache = self.cache.borrow_mut();
        let mut changed = false;
        for result in worker.results.try_iter() {
            if let Some(cached) = cache.get_mut(&result.key) {
                cached.pending = false;
                cached.next_check = Instant::now() + RECHECK_INTERVAL;
                cached.stamp = Some(result.stamp);
                if let Some(image) = result.update {
                    cached.image = image;
                    changed = true;
                }
            }
        }
        changed
    }

    pub fn image(
        &self,
        target: &str,
        explicit: Option<&str>,
        physical_size: f64,
    ) -> Option<ImageData> {
        let pixels = [64, 128, 256]
            .into_iter()
            .find(|size| f64::from(*size) >= physical_size)
            .unwrap_or(256);
        if let Some(path) = explicit {
            let (image, finished) = self.get(Key {
                path: path.into(),
                pixels,
                explicit: true,
            });
            if image.is_some() || !finished {
                return image;
            }
        }
        if !program_path(Path::new(target)) {
            return None;
        }
        self.get(Key {
            path: target.into(),
            pixels,
            explicit: false,
        })
        .0
    }

    fn get(&self, key: Key) -> (Option<ImageData>, bool) {
        let now = Instant::now();
        let mut cache = self.cache.borrow_mut();
        if cache.len() >= MAX_ENTRIES && !cache.contains_key(&key) {
            let oldest = cache
                .iter()
                .filter(|(_, cached)| !cached.pending)
                .min_by_key(|(_, cached)| cached.last_used)
                .map(|(key, _)| key.clone());
            let Some(oldest) = oldest else {
                return (None, false);
            };
            cache.remove(&oldest);
        }
        let cached = cache.entry(key.clone()).or_insert_with(|| Cached {
            stamp: None,
            image: None,
            pending: false,
            next_check: now,
            last_used: now,
        });
        cached.last_used = now;
        if !cached.pending && cached.next_check <= now {
            let mut worker = self.worker.borrow_mut();
            let wake = self.wake;
            if worker.is_none() {
                *worker = Worker::spawn(wake);
            }
            let request = Request {
                key,
                previous: cached.stamp.clone(),
            };
            cached.pending = worker
                .as_ref()
                .is_some_and(|worker| worker.send.try_send(request).is_ok());
            if !cached.pending {
                cached.next_check = now + Duration::from_millis(250);
            }
        }
        (cached.image.clone(), cached.stamp.is_some())
    }
}

impl Drop for AppFolderIcons {
    fn drop(&mut self) {
        if let Some(Worker {
            send,
            results,
            join,
        }) = self.worker.get_mut().take()
        {
            drop(results);
            drop(send);
            let _ = join.join();
        }
    }
}

impl Worker {
    fn spawn(wake: fn()) -> Option<Self> {
        let (send, requests) = mpsc::sync_channel(64);
        let (output, results) = mpsc::channel();
        let join = thread::Builder::new()
            .name("app-folder-icons".into())
            .spawn(move || {
                let com = unsafe { CoInitializeEx(None, COINIT_APARTMENTTHREADED) }.is_ok();
                loop {
                    if com {
                        unsafe {
                            let mut message = MSG::default();
                            while PeekMessageW(&mut message, None, 0, 0, PM_REMOVE).as_bool() {
                                DispatchMessageW(&message);
                            }
                        }
                    }
                    match requests.recv_timeout(Duration::from_millis(250)) {
                        Ok(request) => {
                            if output.send(load(request, com)).is_err() {
                                break;
                            }
                            wake();
                        }
                        Err(mpsc::RecvTimeoutError::Timeout) => {}
                        Err(mpsc::RecvTimeoutError::Disconnected) => break,
                    }
                }
                if com {
                    unsafe { CoUninitialize() };
                }
            })
            .ok()?;
        Some(Self {
            send,
            results,
            join,
        })
    }
}

fn load(request: Request, com: bool) -> Result {
    let key = request.key;
    let stamp = resolve_file(&key);
    let update = if request.previous.as_ref() == Some(&stamp) {
        None
    } else {
        let image = stamp
            .as_ref()
            .and_then(|file| {
                if key.explicit {
                    decode(&file.path, file.bytes, key.pixels)
                } else if com {
                    dotisle_shell_icon::shell_icon(file.path.as_os_str(), key.pixels)
                } else {
                    None
                }
            })
            .and_then(|rgba| {
                let (width, height) = rgba.dimensions();
                rgba.pixels().any(|pixel| pixel[3] > 0).then(|| ImageData {
                    data: Blob::new(Arc::new(rgba.into_raw())),
                    format: ImageFormat::Rgba8,
                    alpha_type: ImageAlphaType::Alpha,
                    width,
                    height,
                })
            });
        Some(image)
    };
    Result { key, stamp, update }
}

fn program_path(path: &Path) -> bool {
    path.extension()
        .is_some_and(|ext| ext.eq_ignore_ascii_case("exe") || ext.eq_ignore_ascii_case("lnk"))
}

fn resolve_file(key: &Key) -> Option<FileStamp> {
    let path = Path::new(&key.path);
    if key.path.contains(['\0', '"', '|', '<', '>', '*', '?']) {
        return None;
    }
    let stamp = |path: PathBuf| {
        let path = std::path::absolute(path).ok()?;
        let metadata = fs::metadata(&path).ok()?;
        metadata.is_file().then(|| FileStamp {
            path,
            modified: metadata.modified().ok(),
            bytes: metadata.len(),
        })
    };
    if key.explicit || path.components().count() != 1 {
        return stamp(path.to_path_buf());
    }
    // Resolve bare program names on the worker, without launching them.
    let system_root = std::env::var_os("SystemRoot").map(PathBuf::from);
    let system = system_root
        .iter()
        .flat_map(|root| [root.join("System32"), root.clone()]);
    let path_dirs = std::env::var_os("PATH").unwrap_or_default();
    system
        .chain(std::env::split_paths(&path_dirs))
        .map(|dir| dir.join(path))
        .chain(std::iter::once(path.into()))
        .find_map(stamp)
}

fn decode(path: &Path, bytes: u64, pixels: u32) -> Option<image::RgbaImage> {
    if bytes > MAX_IMAGE_BYTES {
        return None;
    }
    let mut reader = image::ImageReader::open(path)
        .ok()?
        .with_guessed_format()
        .ok()?;
    if !matches!(
        reader.format(),
        Some(
            image::ImageFormat::Png
                | image::ImageFormat::Jpeg
                | image::ImageFormat::Bmp
                | image::ImageFormat::Ico
        )
    ) {
        return None;
    }
    let mut limits = image::Limits::default();
    limits.max_image_width = Some(4096);
    limits.max_image_height = Some(4096);
    limits.max_alloc = Some(64 * 1024 * 1024);
    reader.limits(limits);
    let decoded = reader.decode().ok()?;
    if decoded.width().max(decoded.height()) > pixels {
        Some(decoded.thumbnail(pixels, pixels).into_rgba8())
    } else {
        Some(decoded.into_rgba8())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::apple_desktop::{app_folder_entries, AppGlyph};
    use dotisle_domain::widget_config::Config;
    use std::{
        os::windows::ffi::OsStrExt,
        sync::atomic::{AtomicUsize, Ordering},
    };
    use windows::{
        core::{Interface, PCWSTR},
        Win32::{
            System::Com::{CoCreateInstance, IPersistFile, CLSCTX_INPROC_SERVER},
            UI::Shell::{IShellLinkW, ShellLink},
        },
    };

    struct Scratch(PathBuf);

    impl Scratch {
        fn new() -> Self {
            static NEXT: AtomicUsize = AtomicUsize::new(0);
            let index = NEXT.fetch_add(1, Ordering::Relaxed);
            let path = std::env::temp_dir()
                .join(format!("dotisle-appfolder-{}-{index}", std::process::id()));
            fs::create_dir_all(&path).unwrap();
            Self(path)
        }
    }

    impl Drop for Scratch {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    fn explorer() -> PathBuf {
        PathBuf::from(std::env::var_os("SystemRoot").unwrap()).join("explorer.exe")
    }

    fn shortcut(target: &Path, path: &Path) {
        let wide = |p: &Path| {
            p.as_os_str()
                .encode_wide()
                .chain(Some(0))
                .collect::<Vec<_>>()
        };
        let target = wide(target);
        let path = wide(path);
        thread::spawn(move || unsafe {
            CoInitializeEx(None, COINIT_APARTMENTTHREADED).ok().unwrap();
            {
                let link: IShellLinkW =
                    CoCreateInstance(&ShellLink, None, CLSCTX_INPROC_SERVER).unwrap();
                link.SetPath(PCWSTR(target.as_ptr())).unwrap();
                let file: IPersistFile = link.cast().unwrap();
                file.Save(PCWSTR(path.as_ptr()), true).unwrap();
            }
            CoUninitialize();
        })
        .join()
        .unwrap();
    }

    fn wait_for<T>(mut ready: impl FnMut() -> Option<T>) -> T {
        let deadline = Instant::now() + Duration::from_secs(5);
        loop {
            if let Some(result) = ready() {
                return result;
            }
            assert!(
                Instant::now() < deadline,
                "timed out waiting for app folder icon"
            );
            thread::sleep(Duration::from_millis(10));
        }
    }

    fn wait_for_image(
        cache: &AppFolderIcons,
        target: &str,
        explicit: Option<&str>,
        pixels: f64,
    ) -> ImageData {
        wait_for(|| {
            cache.poll();
            cache.image(target, explicit, pixels)
        })
    }

    #[test]
    fn app_folder_parses_old_and_new_formats() {
        let config = Config {
            items: vec![
                r" C:\Tools\solo.exe ".into(),
                r"  示例 | C:\Tools\example.lnk  ".into(),
                r"程序|C:\Tools\program.exe| C:\Pictures\程序.ico ".into(),
                r"空路径|C:\Tools\empty.exe| ".into(),
            ],
            ..Default::default()
        };
        let entries = app_folder_entries(&config);
        assert_eq!(
            (&*entries[0].name, &*entries[0].target),
            ("solo", r"C:\Tools\solo.exe")
        );
        assert_eq!(
            (&*entries[1].name, &*entries[1].target),
            ("示例", r"C:\Tools\example.lnk")
        );
        assert_eq!(entries[1].icon_path, None);
        assert_eq!(
            (&*entries[2].name, &*entries[2].target),
            ("程序", r"C:\Tools\program.exe")
        );
        assert_eq!(
            entries[2].icon_path.as_deref(),
            Some(r"C:\Pictures\程序.ico")
        );
        assert_eq!(entries[3].icon_path, None);
        assert!(matches!(entries[0].glyph, AppGlyph::Initial('S')));
        let defaults = app_folder_entries(&Config::default());
        assert_eq!(defaults.len(), 9);
        assert!(defaults
            .iter()
            .all(|entry| !matches!(entry.glyph, AppGlyph::Initial(_))));
    }

    #[test]
    fn app_folder_unreadable_overrides_and_targets_keep_fallback() {
        let dir = Scratch::new();
        let broken = dir.0.join("broken.png");
        fs::write(&broken, b"not a PNG").unwrap();
        let invalid = dir.0.join("invalid|icon.png");
        let missing = dir.0.join("missing.ico");
        let target = dir.0.join("missing.exe");
        let cache = AppFolderIcons::new(|| {});
        let target = target.to_str().unwrap();
        for path in [&broken, &invalid, &missing] {
            let explicit = Some(path.to_str().unwrap());
            wait_for(|| {
                cache.poll();
                assert!(cache.image(target, explicit, 64.).is_none());
                let entries = cache.cache.borrow();
                (entries.len() >= 2 && entries.values().all(|entry| entry.stamp.is_some()))
                    .then_some(())
            });
        }
        let explorer = explorer();
        let actual = wait_for_image(&cache, explorer.to_str().unwrap(), broken.to_str(), 64.);
        assert!(actual.width >= 32 && actual.height >= 32);
    }

    #[test]
    fn app_folder_reuses_cached_image_and_invalidates_mtime_and_size() {
        let dir = Scratch::new();
        let file = dir.0.join("icon.ico");
        let save = |color| {
            image::RgbaImage::from_pixel(128, 128, image::Rgba(color))
                .save(&file)
                .unwrap()
        };
        save([240, 0, 0, 255]);
        let cache = AppFolderIcons::new(|| {});
        let path = file.to_str();
        let first = wait_for_image(&cache, "example.exe", path, 64.);
        let cached = cache.image("example.exe", path, 64.).unwrap();
        assert_eq!(first.data.id(), cached.data.id());
        assert_eq!(first.width, 64);
        let large = wait_for_image(&cache, "example.exe", path, 125.);
        assert_eq!(large.width, 128);
        let key = Key {
            path: file.to_str().unwrap().into(),
            pixels: 64,
            explicit: true,
        };
        cache.cache.borrow_mut().get_mut(&key).unwrap().next_check = Instant::now();
        cache.image("example.exe", path, 64.);
        wait_for(|| {
            cache.poll();
            (!cache.cache.borrow()[&key].pending).then_some(())
        });
        assert_eq!(
            cache.image("example.exe", path, 64.).unwrap().data.id(),
            first.data.id()
        );
        save([0, 240, 0, 255]);
        fs::File::options()
            .write(true)
            .open(&file)
            .unwrap()
            .set_modified(SystemTime::now() + Duration::from_secs(2))
            .unwrap();
        cache.cache.borrow_mut().get_mut(&key).unwrap().next_check = Instant::now();
        let updated = wait_for(|| {
            cache.poll();
            cache
                .image("example.exe", path, 64.)
                .filter(|image| image.data.id() != first.data.id())
        });
        assert_eq!(&updated.data.data()[0..4], &[0, 240, 0, 255]);
    }

    #[test]
    fn app_folder_reads_real_executable_and_shortcut_icons() {
        let dir = Scratch::new();
        let exe = explorer();
        let link = dir.0.join("Explorer.lnk");
        shortcut(&exe, &link);
        let cache = AppFolderIcons::new(|| {});
        for path in [&exe, &link] {
            let image = wait_for_image(&cache, path.to_str().unwrap(), None, 64.);
            assert!(image.width >= 32 && image.height >= 32);
            assert!(
                image
                    .data
                    .data()
                    .chunks_exact(4)
                    .any(|p| p[3] > 0 && p[0] > 180 && p[1] > 120 && p[2] < 120),
                "no Explorer icon color in {}",
                path.display()
            );
        }
    }

    #[test]
    #[ignore = "requires a hardware GPU and DOTISLE_APPFOLDER_EVIDENCE"]
    fn app_folder_gpu_captures_real_icons_in_both_layouts() {
        use crate::{
            desktop_cards::{render_allegro_card, AllegroCardContext},
            draw::Text,
            gpu::Gpu,
            model::Model,
        };
        use dotisle_domain::desktop_widgets::{Kind, Placement, Size};
        use serde_json::json;
        use vello::{kurbo::Affine, Scene};

        let out = PathBuf::from(std::env::var_os("DOTISLE_APPFOLDER_EVIDENCE").unwrap());
        fs::create_dir_all(&out).unwrap();
        let dir = Scratch::new();
        let exe = explorer();
        let link = dir.0.join("Explorer.lnk");
        shortcut(&exe, &link);
        let explicit = dir.0.join("custom.png");
        image::RgbaImage::from_fn(96, 96, |x, y| {
            let distance = (x as i32 - 48).pow(2) + (y as i32 - 48).pow(2);
            if distance > 44 * 44 {
                image::Rgba([0, 0, 0, 0])
            } else if (x + y) / 18 % 2 == 0 {
                image::Rgba([14, 165, 233, 255])
            } else {
                image::Rgba([124, 58, 237, 255])
            }
        })
        .save(&explicit)
        .unwrap();
        let missing = dir.0.join("missing.exe");
        let items = vec![
            format!("资源管理器|{}", exe.display()),
            format!("快捷方式|{}", link.display()),
            format!("自定义|{}|{}", exe.display(), explicit.display()),
            format!("Fallback|{}", missing.display()),
        ];
        let model = Model::new();
        let mut text = Text::new_lazy_japanese();
        let mut gpu = Gpu::new();
        for (caption, dpi, name) in [
            ("4", 1., "appfolder-four-100.png"),
            ("9", 2., "appfolder-nine-200.png"),
        ] {
            let cache = AppFolderIcons::new(|| {});
            let placement: Placement = serde_json::from_value(json!({
                "id": "issue-15", "kind": Kind::AppFolder, "size": Size::Small, "x": 0, "y": 0,
                "material": "solidLight", "opacity": 1., "config": {"caption": caption, "items": items},
            })).unwrap();
            let (w, h) = placement.dimensions();
            let context = AllegroCardContext {
                placement: &placement,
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
                app_folder_icons: Some((&cache, dpi)),
                pro: None,
                stack_info: None,
                quote_index: 0,
            };
            let view = wait_for(|| {
                cache.poll();
                let view = render_allegro_card(&model, &mut text, &context);
                let cache = cache.cache.borrow();
                (cache.values().filter(|entry| entry.image.is_some()).count() == 3).then_some(view)
            });
            let mut scene = Scene::new();
            scene.append(&view.scene, Some(Affine::scale(dpi)));
            let path = out.join(name);
            gpu.capture(&scene, (w * dpi) as u32, (h * dpi) as u32, &path)
                .unwrap();
            let pixels = image::open(&path).unwrap().into_rgba8();
            assert!(
                pixels
                    .pixels()
                    .filter(|p| p[3] > 128 && p[0] > 210 && p[1] > 145 && p[2] < 100)
                    .count()
                    > 20
            );
            assert!(
                pixels
                    .pixels()
                    .filter(|p| p[3] > 128 && p[0] > 100 && p[0] < 150 && p[1] < 85 && p[2] > 215)
                    .count()
                    > 20
            );
        }
    }
}
