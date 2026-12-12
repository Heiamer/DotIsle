use std::{
    fs,
    io::{ErrorKind, Write},
    path::Path,
    sync::atomic::{AtomicU64, Ordering},
};

#[cfg(windows)]
fn replace(source: &Path, target: &Path) -> std::io::Result<()> {
    use std::os::windows::ffi::OsStrExt;
    use windows::{
        core::{HRESULT, PCWSTR},
        Win32::Foundation::{ERROR_ACCESS_DENIED, ERROR_SHARING_VIOLATION},
        Win32::Storage::FileSystem::{MoveFileExW, MOVEFILE_REPLACE_EXISTING, MOVEFILE_WRITE_THROUGH},
    };
    let wide = |path: &Path| {
        path.as_os_str().encode_wide().chain(Some(0)).collect::<Vec<_>>()
    };
    let source = wide(source);
    let target = wide(target);
    let attempt = || unsafe {
        MoveFileExW(
            PCWSTR(source.as_ptr()),
            PCWSTR(target.as_ptr()),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH,
        )
    };
    for delay_ms in [1, 2, 4, 8, 16] {
        let Err(error) = attempt() else {
            return Ok(());
        };
        if error.code() != HRESULT::from_win32(ERROR_ACCESS_DENIED.0)
            && error.code() != HRESULT::from_win32(ERROR_SHARING_VIOLATION.0)
        {
            return Err(std::io::Error::other(error));
        }
        std::thread::sleep(std::time::Duration::from_millis(delay_ms));
    }
    attempt().map_err(std::io::Error::other)
}

pub fn persist(path: &Path, data: &[u8]) -> std::io::Result<()> {
    static SEQUENCE: AtomicU64 = AtomicU64::new(0);
    let parent = path.parent().ok_or(ErrorKind::InvalidInput)?;
    let name = path.file_name().ok_or(ErrorKind::InvalidInput)?;
    fs::create_dir_all(parent)?;
    let (temporary, mut file) = loop {
        let sequence = SEQUENCE.fetch_add(1, Ordering::Relaxed);
        let mut candidate = name.to_owned();
        candidate.push(format!(".{}.{sequence}.tmp", std::process::id()));
        let candidate = parent.join(candidate);
        match fs::File::create_new(&candidate) {
            Ok(file) => break (candidate, file),
            Err(error) if error.kind() == ErrorKind::AlreadyExists => continue,
            Err(error) => return Err(error),
        }
    };
    let written = file.write_all(data).and_then(|()| file.sync_all());
    drop(file);
    #[cfg(not(windows))]
    use fs::rename as replace;
    let result = written.and_then(|()| replace(&temporary, path));
    if result.is_err() {
        let _ = fs::remove_file(temporary);
    }
    result
}

pub fn atomic_write(path: &Path, data: &[u8]) -> Result<(), String> {
    persist(path, data).map_err(|error| error.to_string())
}
pub mod io {
pub fn save_settings(path:&std::path::Path,value:&serde_json::Value)->Result<(),String>{super::atomic_write(path,&serde_json::to_vec_pretty(value).map_err(|e|e.to_string())?)}
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{sync::Barrier, thread};

    #[test]
    fn failed_replace_removes_only_its_own_temporary_file() {
        let pid = std::process::id();
        let dir = std::env::temp_dir().join(format!("dotisle-storage-error-{pid}"));
        fs::create_dir(&dir).unwrap();
        let target = dir.join("settings.json");
        fs::create_dir(&target).unwrap();
        let other = dir.join("unrelated.tmp");
        fs::write(&other, b"keep").unwrap();
        assert!(atomic_write(&target, b"data").is_err());
        assert_eq!(fs::read(&other).unwrap(), b"keep");
        fs::remove_file(other).unwrap();
        fs::remove_dir(target).unwrap();
        fs::remove_dir(dir).unwrap();
    }

    #[test]
    fn concurrent_writes_publish_whole_files_and_leave_other_temps_alone() {
        let pid = std::process::id();
        let dir = std::env::temp_dir().join(format!("dotisle-storage-{pid}"));
        fs::create_dir(&dir).unwrap();
        let path = dir.join("settings.json");
        let other = path.with_extension(format!("{pid}.tmp"));
        let reserved = dir.join(format!("settings.json.{pid}.0.tmp"));
        fs::write(&other, b"other").unwrap();
        fs::write(&reserved, b"reserved").unwrap();
        let barrier = Barrier::new(8);
        let results = thread::scope(|scope| {
            let (path, barrier) = (&path, &barrier);
            let handles: Vec<_> = (0..8u8)
                .map(|index| {
                    let data = vec![index; 65536];
                    scope.spawn(move || {
                        barrier.wait();
                        atomic_write(path, &data)
                    })
                })
                .collect();
            handles.into_iter().map(|handle| handle.join().unwrap()).collect::<Vec<_>>()
        });
        let saved = fs::read(&path).unwrap();
        let untouched = fs::read(&other).ok();
        let occupied = fs::read(&reserved).ok();
        fs::remove_file(path).unwrap();
        fs::remove_file(other).unwrap();
        fs::remove_file(reserved).unwrap();
        fs::remove_dir(dir).unwrap();
        assert!(results.iter().all(Result::is_ok), "{results:?}");
        assert_eq!(saved.len(), 65536);
        assert!(saved.iter().all(|byte| *byte == saved[0]));
        assert_eq!(untouched.as_deref(), Some(b"other".as_slice()));
        assert_eq!(occupied.as_deref(), Some(b"reserved".as_slice()));
    }
}

pub mod http {
    pub fn encode(s: &str) -> String {
        const HEX: &[u8; 16] = b"0123456789ABCDEF";
        let mut encoded = String::with_capacity(s.len());
        for byte in s.bytes() {
            if byte.is_ascii_alphanumeric() || b"-_.~".contains(&byte) {
                encoded.push(char::from(byte));
            } else {
                encoded.push('%');
                encoded.push(char::from(HEX[(byte >> 4) as usize]));
                encoded.push(char::from(HEX[(byte & 0x0f) as usize]));
            }
        }
        encoded
    }
}
