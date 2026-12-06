use super::*;
use std::fs;
use std::sync::atomic::{AtomicU64, Ordering};

struct Scratch(PathBuf);

impl Scratch {
    fn new() -> Self {
        static NEXT: AtomicU64 = AtomicU64::new(0);
        let name = format!(
            "dotisle-update-exit-{}-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos(),
            NEXT.fetch_add(1, Ordering::Relaxed),
        );
        let path = std::env::temp_dir().join(name);
        fs::create_dir(&path).unwrap();
        Self(path)
    }

    fn app(&self) -> App {
        let mut app = App::new(PathBuf::new(), self.0.clone(), true);
        app.persist_demo_settings = true;
        app.timers = timers::Store::new(self.0.join("timers.json"));
        app
    }
}

impl Drop for Scratch {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn prepare_update_exit(app: &mut App) -> Value {
    unsafe { app.request(json!({"version": 1, "command": "prepareUpdateExit"})) }
}

#[test]
fn invalid_focus_dll_allows_update_exit_and_preserves_session_file() {
    const CHILD: &str = "DOTISLE_UPDATE_EXIT_BAD_FOCUS_CHILD";
    let scratch = Scratch::new();
    if std::env::var_os(CHILD).is_none() {
        let modules = std::env::var_os("DOTISLE_MODULE_DIR")
            .map(PathBuf::from)
            .unwrap_or_else(|| {
                std::env::current_exe()
                    .unwrap()
                    .parent()
                    .unwrap()
                    .to_path_buf()
            });
        for &(id, _) in dotisle_module_api::MODULES {
            if id != "core" && id != "focus" {
                let filename = dotisle_module_api::filename(id).unwrap();
                fs::copy(modules.join(&filename), scratch.0.join(filename)).unwrap();
            }
        }
        fs::write(scratch.0.join("dotisle_focus.dll"), b"not a PE image").unwrap();
        // Module handles are cached per process. Load the invalid DLL in a fresh process.
        let output = std::process::Command::new(std::env::current_exe().unwrap())
            .args([
                "--exact",
                "update_exit_tests::invalid_focus_dll_allows_update_exit_and_preserves_session_file",
            ])
            .env("DOTISLE_MODULE_DIR", &scratch.0)
            .env(CHILD, "1")
            .output()
            .unwrap();
        let stdout = String::from_utf8_lossy(&output.stdout);
        assert!(
            output.status.success() && stdout.contains("1 passed"),
            "{stdout}\n{}",
            String::from_utf8_lossy(&output.stderr)
        );
        return;
    }

    let session_file = scratch.0.join("timers.json");
    let existing_session = b"[\n]\n";
    fs::write(&session_file, existing_session).unwrap();
    let mut app = scratch.app();
    let error = app.timers.error.as_deref().unwrap();
    assert!(
        error.contains("dotisle_focus.dll") && error.contains("193"),
        "{error}"
    );
    assert_eq!(prepare_update_exit(&mut app), json!({"success": true}));
    assert!(scratch.0.join("settings.json").is_file());
    assert_eq!(fs::read(session_file).unwrap(), existing_session);
    let log_path = fs::read_dir(scratch.0.join("Logs"))
        .unwrap()
        .next()
        .unwrap()
        .unwrap()
        .path();
    let log = fs::read_to_string(log_path).unwrap();
    assert!(
        log.contains("skipping focus.store.persist") && log.contains("193"),
        "{log}"
    );
}

#[test]
fn healthy_focus_dll_persists_the_current_session_for_update_exit() {
    let scratch = Scratch::new();
    let mut app = scratch.app();
    let id = app.timers.create(&json!({"mode": "stopwatch"})).unwrap();
    let session_file = scratch.0.join("timers.json");
    let before = fs::read(&session_file).unwrap();
    let elapsed = 1234;
    app.timers.items[0].elapsed_ms = elapsed;

    assert_eq!(prepare_update_exit(&mut app), json!({"success": true}));
    let after = fs::read(session_file).unwrap();
    assert_ne!(after, before);
    let saved: Value = serde_json::from_slice(&after).unwrap();
    assert_eq!(saved[0]["id"], id);
    assert_eq!(saved[0]["elapsedMs"], elapsed);
}

#[test]
fn update_exit_rejects_bad_protocol_and_settings_write_failure() {
    let scratch = Scratch::new();
    let mut app = scratch.app();
    assert_eq!(
        unsafe { app.request(json!({"version": 0, "command": "prepareUpdateExit"})) },
        json!({"success": false, "message": "请求版本无效"})
    );
    let settings_file = scratch.0.join("settings.json");
    assert!(!settings_file.exists());
    fs::create_dir(&settings_file).unwrap();
    let expected_error = io::save_settings(&settings_file, &app.settings).unwrap_err();
    assert_eq!(
        prepare_update_exit(&mut app),
        json!({"success": false, "message": expected_error})
    );
    assert!(!scratch.0.join("timers.json").exists());
}

#[test]
fn update_exit_reports_focus_session_write_failure() {
    let scratch = Scratch::new();
    fs::create_dir(scratch.0.join("timers.json")).unwrap();
    let mut app = scratch.app();
    assert!(app.timers.error.is_none());
    let expected_error = app.timers.persist().unwrap_err();
    assert_eq!(
        prepare_update_exit(&mut app),
        json!({"success": false, "message": expected_error})
    );
}
