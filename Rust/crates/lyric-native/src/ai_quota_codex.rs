//! Codex's local app-server exposes authenticated account limits over stdio.
use serde_json::{json, Value};
use std::{
    io::{BufRead, BufReader, Read, Write},
    os::windows::process::CommandExt,
    path::PathBuf,
    process::{Command, Stdio},
    sync::{atomic::{AtomicBool, Ordering}, mpsc},
    time::{Duration, Instant},
};

fn executable() -> Option<PathBuf> {
    let root = PathBuf::from(std::env::var_os("LOCALAPPDATA")?).join("OpenAI/Codex/bin");
    std::fs::read_dir(root).into_iter().flatten().flatten()
        .filter_map(|entry| {
            let path = entry.path().join("codex.exe");
            let time = path.metadata().ok()?.modified().ok()?;
            Some((time, path))
        }).max_by_key(|(time, _)| *time).map(|(_, path)| path)
        .or_else(|| std::env::var_os("PATH").and_then(|path|
            std::env::split_paths(&path).map(|dir| dir.join("codex.exe")).find(|path| path.is_file())))
}

pub(super) fn read_account(cancel: &AtomicBool) -> Option<Value> {
    if cancel.load(Ordering::Acquire) { return None; }
    let mut child = Command::new(executable()?).args(["app-server", "--listen", "stdio://"])
        .creation_flags(0x08000000) // CREATE_NO_WINDOW
        .stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(Stdio::null()).spawn().ok()?;
    let result = (|| {
        let mut input = child.stdin.take()?;
        let output = child.stdout.take()?;
        let (tx, rx) = mpsc::channel();
        std::thread::Builder::new().name("codex-quota-rpc".into()).spawn(move || {
            let mut output = BufReader::new(output.take(2 * 1024 * 1024));
            fn send(input: &mut impl Write, message: Value) -> std::io::Result<()> {
                writeln!(input, "{message}")?;
                input.flush()
            }
            if send(&mut input, json!({"id":1,"method":"initialize","params":{"clientInfo":{"name":"dotisle","version":env!("CARGO_PKG_VERSION")}}})).is_err() { return; }
            let mut line = String::new();
            while output.read_line(&mut line).is_ok_and(|len| len > 0) {
                if let Ok(reply) = serde_json::from_str::<Value>(&line) {
                    match reply["id"].as_u64() {
                        Some(1) if reply["error"].is_null() => {
                            if send(&mut input, json!({"method":"initialized"})).is_err() ||
                                send(&mut input, json!({"id":2,"method":"account/rateLimits/read"})).is_err() { break; }
                        }
                        Some(2) => { let _ = tx.send(convert(&reply["result"]["rateLimits"])); break; }
                        _ => {}
                    }
                }
                line.clear();
            }
        }).ok()?;
        let deadline = Instant::now() + Duration::from_secs(8);
        while Instant::now() < deadline && !cancel.load(Ordering::Acquire) {
            match rx.recv_timeout(Duration::from_millis(100)) {
                Ok(result) => return result,
                Err(mpsc::RecvTimeoutError::Disconnected) => break,
                Err(mpsc::RecvTimeoutError::Timeout) => {}
            }
        }
        None
    })();
    let _ = child.kill();
    let _ = child.wait();
    result
}

fn convert(limits: &Value) -> Option<Value> {
    if !limits.is_object() { return None; }
    let window = |name| {
        let data: &Value = &limits[name];
        json!({"used_percent":data["usedPercent"],"window_minutes":data["windowDurationMins"],"resets_at":data["resetsAt"]})
    };
    Some(json!({"limit_id":limits["limitId"],"primary":window("primary"),"secondary":window("secondary")}))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rates_remain_unknown_when_the_account_has_no_limits() {
        assert!(convert(&Value::Null).is_none());
        let limits = convert(&json!({"limitId":"codex","primary":{"usedPercent":18,"windowDurationMins":300,"resetsAt":1900}})).unwrap();
        assert_eq!(limits["primary"], json!({"used_percent":18,"window_minutes":300,"resets_at":1900}));
        assert!(limits["secondary"]["used_percent"].is_null());
    }
}
