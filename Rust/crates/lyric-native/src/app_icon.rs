use base64::{engine::general_purpose::STANDARD, Engine};
use std::{
    collections::HashMap,
    sync::{mpsc, Arc},
    thread,
    time::{Duration, Instant},
};
use vello::peniko::ImageData;
use windows::Win32::{
    System::Com::{CoInitializeEx, CoUninitialize, COINIT_APARTMENTTHREADED},
    UI::WindowsAndMessaging::{DispatchMessageW, PeekMessageW, MSG, PM_REMOVE},
};

const MAX_ENTRIES: usize = 96;
const RETRY_MISSING: Duration = Duration::from_secs(300);

pub fn shell_icon(id: &str, pixels: u32) -> Option<Vec<u8>> {
    dotisle_module_api::call("notifications", "shell_icon", serde_json::json!({"id":id,"pixels":pixels}))
        .ok().and_then(|v| serde_json::from_value(v).ok()).flatten()
}

pub fn pixels(physical_size: f64) -> u32 {
    [64, 128, 256].into_iter().find(|size| f64::from(*size) >= physical_size).unwrap_or(256)
}

#[derive(Clone, Debug, Eq, Hash, PartialEq)]
struct Key {
    source: String,
    pixels: u32,
}

#[derive(Clone)]
pub struct Icon {
    pub image: ImageData,
    pub png: Arc<str>,
}

#[derive(Clone)]
pub enum Lookup {
    Pending,
    Missing(Instant),
    Ready(Icon),
}

impl Lookup {
    pub fn image(self) -> Option<ImageData> {
        match self {
            Self::Ready(icon) => Some(icon.image),
            _ => None,
        }
    }
}

struct Worker {
    send: mpsc::SyncSender<Key>,
    results: mpsc::Receiver<(Key, Lookup)>,
}

impl Worker {
    fn spawn(load: fn(&str, u32) -> Option<Vec<u8>>) -> Option<Self> {
        let (send, requests) = mpsc::sync_channel::<Key>(32);
        let (output, results) = mpsc::channel();
        thread::Builder::new().name("notification-source-icons".into()).spawn(move || {
            let initialized = unsafe { CoInitializeEx(None, COINIT_APARTMENTTHREADED) }.is_ok();
            loop {
                if initialized {
                    unsafe {
                        let mut message = MSG::default();
                        while PeekMessageW(&mut message, None, 0, 0, PM_REMOVE).as_bool() {
                            DispatchMessageW(&message);
                        }
                    }
                }
                match requests.recv_timeout(Duration::from_millis(100)) {
                    Ok(key) => {
                        let icon = initialized.then(|| load(&key.source, key.pixels)).flatten()
                            .and_then(|raw| {
                                let image = crate::renderer::Renderer::decode_notification_icon(&raw).ok()?;
                                Some(Icon { image, png: STANDARD.encode(raw).into() })
                            });
                        let result = icon.map(Lookup::Ready)
                            .unwrap_or_else(|| Lookup::Missing(Instant::now() + RETRY_MISSING));
                        if output.send((key, result)).is_err() {
                            break;
                        }
                    }
                    Err(mpsc::RecvTimeoutError::Timeout) => {}
                    Err(mpsc::RecvTimeoutError::Disconnected) => break,
                }
            }
            if initialized {
                unsafe { CoUninitialize(); }
            }
        }).ok()?;
        Some(Self { send, results })
    }
}

#[derive(Default)]
pub struct Cache {
    worker: Option<Worker>,
    entries: HashMap<Key, (Lookup, Instant)>,
}

impl Cache {
    pub fn get(&mut self, source: &str, pixels: u32) -> Lookup {
        self.get_with(source, pixels, shell_icon)
    }

    fn get_with(&mut self, source: &str, pixels: u32, load: fn(&str, u32) -> Option<Vec<u8>>) -> Lookup {
        let source = source.trim();
        let now = Instant::now();
        if source.is_empty() || source.len() > 4096 || source == "LyricIsland" || source.starts_with("LyricIsland.") {
            return Lookup::Missing(now + RETRY_MISSING);
        }
        if let Some(worker) = &self.worker {
            for (key, result) in worker.results.try_iter() {
                if let Some(entry) = self.entries.get_mut(&key) {
                    entry.0 = result;
                }
            }
        }
        let key = Key { source: source.into(), pixels };
        if let Some((lookup, last_used)) = self.entries.get_mut(&key) {
            *last_used = now;
            if !matches!(lookup, Lookup::Missing(retry) if *retry <= now) {
                return lookup.clone();
            }
        } else if self.entries.len() >= MAX_ENTRIES {
            let oldest = self.entries.iter()
                .filter(|(_, (lookup, _))| !matches!(lookup, Lookup::Pending))
                .min_by_key(|(_, (_, used))| *used)
                .map(|(key, _)| key.clone());
            if let Some(oldest) = oldest {
                self.entries.remove(&oldest);
            } else {
                return Lookup::Pending;
            }
        }
        if self.worker.is_none() {
            self.worker = Worker::spawn(load);
        }
        if self.worker.as_ref().is_some_and(|worker| worker.send.try_send(key.clone()).is_ok()) {
            self.entries.insert(key, (Lookup::Pending, now));
        }
        Lookup::Pending
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::{AtomicUsize, Ordering};

    #[test]
    fn notification_icon_cache_is_async_shared_by_size_and_caches_misses() {
        static CALLS: AtomicUsize = AtomicUsize::new(0);
        fn load(id: &str, size: u32) -> Option<Vec<u8>> {
            CALLS.fetch_add(1, Ordering::Relaxed);
            if id == "missing" { return None; }
            let mut bytes = std::io::Cursor::new(Vec::new());
            image::DynamicImage::ImageRgba8(image::RgbaImage::from_pixel(size, size, image::Rgba([12, 34, 56, 255])))
                .write_to(&mut bytes, image::ImageFormat::Png).unwrap();
            Some(bytes.into_inner())
        }
        fn wait(cache: &mut Cache, id: &str, size: u32) -> Lookup {
            let deadline = Instant::now() + Duration::from_secs(5);
            loop {
                let result = cache.get_with(id, size, load);
                if !matches!(result, Lookup::Pending) { return result; }
                assert!(Instant::now() < deadline, "icon request did not finish");
                thread::sleep(Duration::from_millis(10));
            }
        }
        let mut cache = Cache::default();
        assert!(matches!(cache.get_with("", 64, load), Lookup::Missing(_)));
        assert!(cache.worker.is_none());
        assert!(matches!(cache.get_with("Example.Id", 64, load), Lookup::Pending));
        let first = wait(&mut cache, "Example.Id", 64).image().unwrap();
        let same = wait(&mut cache, "Example.Id", 64).image().unwrap();
        assert_eq!(first.data.id(), same.data.id());
        assert_eq!(wait(&mut cache, "Example.Id", 128).image().unwrap().width, 128);
        for _ in 0..2 {
            assert!(matches!(wait(&mut cache, "missing", 64), Lookup::Missing(_)));
        }
        assert_eq!(CALLS.load(Ordering::Relaxed), 3);
    }
}
