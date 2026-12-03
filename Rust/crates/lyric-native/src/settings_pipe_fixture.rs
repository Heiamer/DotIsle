//! Opt-in integration fixture for the production Go settings center. No island
//! HWND, workers for media/notifications, real user files, hotkeys or startup.
use super::*;

const UPDATES: [&str; 5] = [
    "IslandSizeMode",
    "HideIslandWhenFullscreen",
    "DeviceRemindersEnabled",
    "VerificationCodeEnabled",
    "MotionRadius",
];

#[test]
#[ignore = "driven by the isolated control-center HWND integration runner"]
fn private_settings_pipe() {
    let run =
        PathBuf::from(std::env::var_os("DOTISLE_SETTINGS_QA_RUN").expect("private run directory"));
    assert!(run.is_absolute());
    // Never open an existing profile or name the ordinary settings pipe. Each
    // server gets its own freshly created root, including its IPC error logs.
    let tag = format!(
        "{}-{}",
        std::process::id(),
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos()
    );
    let private = run.join(&tag);
    std::fs::create_dir(&private).unwrap();
    std::env::set_var("APPDATA", &private);
    std::env::set_var("LOCALAPPDATA", &private);
    let pipe = format!("LyricIsland.Settings.test.e-apply-{tag}");
    std::env::set_var("LYRICISLAND_TEST_PIPE", &pipe);
    let data = io::data_directory();
    std::fs::create_dir(&data).unwrap();
    let path = data.join("settings.json");
    let mut settings = config::defaults();
    settings["SettingsTheme"] = json!("Light");
    settings["IslandSizeMode"] = json!("Classic");
    settings["HideIslandWhenFullscreen"] = json!(true);
    settings["DeviceRemindersEnabled"] = json!(false);
    settings["VerificationCodeEnabled"] = json!(true);
    settings["TodoIslandEnabled"] = json!(false);
    settings["Motion"]["Radius"] = json!(27.);
    io::save_settings(&path, &settings).unwrap();
    let mut app = App::new(private.clone(), data.clone(), true);
    app.settings = config::load(&path);
    app.persist_demo_settings = true;
    app.pending_page = Some("island".into());
    app.pending_request = 1;
    let initial = app.settings.clone();
    let mut writes = Vec::new();
    let server = Server::new(&pipe, settings_callback);
    let manifest = json!({"dataDir":data,"pipe":pipe,"pid":std::process::id()});
    let pending = run.join("ready.tmp");
    let ready = run.join("ready.json");
    std::fs::write(&pending, manifest.to_string()).unwrap();
    std::fs::rename(pending, ready).unwrap();

    let deadline = Instant::now() + Duration::from_secs(90);
    while !run.join("stop").exists() && Instant::now() < deadline {
        // Same IPC callback and App request handler as the real island, but
        // drained here instead of by the visible island's WM_SETTINGS.
        let requests = std::mem::take(&mut *REQUESTS.get_or_init(Default::default).lock().unwrap());
        for (request, reply) in requests {
            let command = request["command"].as_str().unwrap_or_default();
            let key = request["value"]["key"].as_str().unwrap_or_default();
            let allowed = match command {
                "update" => UPDATES.contains(&key),
                "state" | "pageSeen" => true,
                _ => false,
            };
            let response = if allowed {
                unsafe { app.request(request.clone()) }
            } else {
                json!({"success":false,"message":"not allowed by isolated QA fixture"})
            };
            if command != "state" && command != "pageSeen" {
                writes.push(json!({"request":request,"reply":response}));
            }
            let _ = reply.send(response);
        }
        std::thread::sleep(Duration::from_millis(5));
    }
    server.close();
    drop(app);
    std::fs::write(
        run.join("requests.json"),
        serde_json::to_vec_pretty(&writes).unwrap(),
    )
    .unwrap();
    std::fs::write(
        run.join("initial.json"),
        serde_json::to_vec_pretty(&initial).unwrap(),
    )
    .unwrap();
}

#[test]
#[ignore = "loads the completed private run in a fresh process"]
fn private_settings_reload() {
    let run =
        PathBuf::from(std::env::var_os("DOTISLE_SETTINGS_QA_RUN").expect("private run directory"));
    let manifest = io::read_settings(&run.join("ready.json"));
    let data = PathBuf::from(
        manifest["dataDir"]
            .as_str()
            .expect("fixture data directory"),
    );
    assert!(data.starts_with(&run) && data.ends_with("LyricIsland"));
    let loaded = config::load(&data.join("settings.json"));
    std::fs::write(
        run.join("reloaded.json"),
        serde_json::to_vec_pretty(&loaded).unwrap(),
    )
    .unwrap();
    std::fs::write(run.join("reload-pid.txt"), std::process::id().to_string()).unwrap();
}
