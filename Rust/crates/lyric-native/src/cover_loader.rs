use crate::renderer::{PreparedCover, Renderer};
use base64::Engine;
use std::path::{Path, PathBuf};
use std::sync::mpsc::{self, Receiver, TryRecvError};

type CoverResult = Result<Option<PreparedCover>, String>;
type CoverOutcome = (u64, CoverResult, Option<PathBuf>);

#[derive(Default)]
pub struct CoverLoader {
    running: Option<Receiver<(CoverResult, Option<PathBuf>)>>,
    latest: Option<(u64, Option<String>)>,
    current: Option<u64>,
}

impl CoverLoader {
    pub fn request(&mut self, version: u64, encoded: Option<String>) {
        self.latest = Some((version, encoded));
        self.current = None;
    }

    pub fn cancel(&mut self) {
        self.latest = None;
        self.current = None;
    }

    pub fn busy(&self) -> bool {
        self.latest.is_some() || self.running.is_some()
    }

    pub fn poll(&mut self, data: &Path) -> Option<CoverOutcome> {
        if let Some(receiver) = &self.running {
            let (result, preview) = match receiver.try_recv() {
                Ok(value) => value,
                Err(TryRecvError::Empty) => return None,
                Err(TryRecvError::Disconnected) => (Err("封面加载线程意外退出".into()), None),
            };
            self.running = None;
            if let Some(version) = self.current.take() {
                return Some((version, result, preview));
            }
        }
        let (version, encoded) = self.latest.take()?;
        let Some(encoded) = encoded else {
            return Some((version, Ok(None), None));
        };
        let cache = data.join("Cache/MusicPreview");
        let (sender, receiver) = mpsc::channel();
        let worker = std::thread::Builder::new().name("music-cover".into()).spawn(move || {
            let result = base64::engine::general_purpose::STANDARD
                .decode(encoded)
                .map_err(|error| error.to_string())
                .and_then(|bytes| Renderer::prepare_cover(Some(&bytes)));
            let mut preview = None;
            if let Ok(Some(cover)) = &result {
                preview = save_preview(&cache, version, cover);
            }
            let _ = sender.send((result, preview));
        });
        if let Err(error) = worker {
            return Some((version, Err(error.to_string()), None));
        }
        self.current = Some(version);
        self.running = Some(receiver);
        None
    }
}

fn save_preview(cache: &Path, version: u64, cover: &PreparedCover) -> Option<PathBuf> {
    let _ = std::fs::create_dir_all(cache);
    let path = cache.join(format!("cover-{version}.png"));
    let saved = cover.save_preview(&path).is_ok().then_some(path);
    if let Ok(entries) = std::fs::read_dir(cache) {
        for entry in entries.flatten() {
            let path = entry.path();
            let old = path.file_stem().and_then(|stem| stem.to_str())
                .and_then(|stem| stem.strip_prefix("cover-"))
                .and_then(|number| number.parse::<u64>().ok())
                .is_some_and(|number| number.saturating_add(2) < version);
            if old && path.extension().is_some_and(|ext| ext == "png") {
                let _ = std::fs::remove_file(path);
            }
        }
    }
    saved
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rapid_changes_only_keep_the_latest_cover() {
        let (sender, receiver) = mpsc::channel();
        let mut loader = CoverLoader { running: Some(receiver), current: Some(1), latest: None };
        for version in 2..100 {
            loader.request(version, Some("obsolete".into()));
            assert!(loader.poll(Path::new(".")).is_none());
        }
        loader.request(100, None);
        sender.send((Err("obsolete".into()), None)).unwrap();
        assert!(matches!(loader.poll(Path::new(".")), Some((100, Ok(None), None))));
        assert!(!loader.busy());
    }

    #[test]
    fn disconnected_worker_does_not_keep_the_renderer_alive() {
        let mut loader = CoverLoader { running: Some(mpsc::channel().1), current: Some(1), latest: None };
        assert!(matches!(loader.poll(Path::new(".")), Some((1, Err(_), None))));
        assert!(!loader.busy());
    }
}
