// SPDX-License-Identifier: Apache-2.0
//! Native adaptation of BrimDeck's daemon discovery and quota summary parser.
use super::{sources, Metric, Reading};
use lyric_backend::http::{antigravity_local_quota, RequestContext};
use serde_json::Value;
use std::{
    path::Path,
    sync::{atomic::AtomicBool, Arc},
    time::{Duration, Instant},
};
use windows::{
    core::PWSTR,
    Win32::{
        Foundation::{CloseHandle, HANDLE},
        System::{
            RemoteDesktop::ProcessIdToSessionId,
            Threading::{
                GetCurrentProcessId, OpenProcess, QueryFullProcessImageNameW, PROCESS_NAME_FORMAT,
                PROCESS_QUERY_LIMITED_INFORMATION,
            },
        },
    },
};

pub(super) const ID: &str = "antigravity";
pub(super) const GEMINI: &str = "Gemini";
pub(super) const SHARED: &str = "Claude / GPT 共享";

fn label(bucket: &Value, display: &str) -> (String, Option<u64>) {
    let id = bucket["bucketId"]
        .as_str()
        .unwrap_or_default()
        .to_ascii_lowercase();
    let window = bucket["window"]
        .as_str()
        .unwrap_or_default()
        .to_ascii_lowercase();
    let window = match window.as_str() {
        "" if id.ends_with("-5h") => "5h",
        "" if id.ends_with("-weekly") => "weekly",
        "" if id.ends_with("-daily") => "daily",
        other => other,
    };
    let (period, minutes) = match window {
        "5h" => ("5 小时", Some(300)),
        "weekly" | "7d" => ("每周", Some(10080)),
        "daily" | "1d" => ("每日", Some(1440)),
        _ => (
            bucket["displayName"]
                .as_str()
                .filter(|s| !s.is_empty())
                .unwrap_or(&id),
            None,
        ),
    };
    let group = if id.contains("argon") {
        "Argon"
    } else if id.starts_with("gemini-") || display.eq_ignore_ascii_case("Gemini Models") {
        GEMINI
    } else if id.starts_with("3p-") || display.eq_ignore_ascii_case("Claude and GPT models") {
        SHARED
    } else {
        display.trim()
    };
    (format!("{group} · {period}"), minutes)
}

fn parse(root: &Value) -> Vec<Metric> {
    let mut result = Vec::new();
    if let Some(groups) = root["response"]["groups"]
        .as_array()
        .or_else(|| root["groups"].as_array())
    {
        for group in groups.iter().take(24) {
            let Some(buckets) = group["buckets"].as_array() else {
                continue;
            };
            for bucket in buckets.iter().take(16) {
                if bucket["disabled"].as_bool() == Some(true) {
                    continue;
                }
                let Some(fraction) =
                    sources::num(&bucket["remainingFraction"]).filter(|n| (0. ..=1.).contains(n))
                else {
                    continue;
                };
                let (name, window) =
                    label(bucket, group["displayName"].as_str().unwrap_or_default());
                result.push(sources::quota(
                    &name.chars().take(96).collect::<String>(),
                    window,
                    (1. - fraction) * 100.,
                    sources::time(&bucket["resetTime"]),
                ));
            }
        }
    }
    if !result.is_empty() {
        return result;
    }
    // Older services expose only per-model quotas. Their reset timestamp is not a window length.
    if let Some(models) =
        root["userStatus"]["cascadeModelConfigData"]["clientModelConfigs"].as_array()
    {
        for model in models.iter().take(32) {
            let (Some(name), Some(fraction)) = (
                model["label"].as_str().filter(|n| !n.trim().is_empty()),
                sources::num(&model["quotaInfo"]["remainingFraction"])
                    .filter(|n| (0. ..=1.).contains(n)),
            ) else {
                continue;
            };
            result.push(sources::quota(
                &name.chars().take(96).collect::<String>(),
                None,
                (1. - fraction) * 100.,
                sources::time(&model["quotaInfo"]["resetTime"]),
            ));
        }
    }
    result
}

#[derive(Default, Clone, Copy, Debug, PartialEq)]
pub(crate) struct Windows {
    pub gemini: [Option<f64>; 2],
    pub shared: [Option<f64>; 2],
}
impl Windows {
    pub fn count(self) -> usize {
        self.gemini.into_iter().chain(self.shared).flatten().count()
    }
}

pub(super) fn windows(reading: &Reading, now: i64) -> Windows {
    let get = |group: &str, minutes: u64| {
        reading
            .metrics
            .iter()
            .filter(|m| {
                m.window == Some(minutes)
                    && m.reset_at.is_none_or(|reset| reset > now)
                    && m.label
                        .split_once(" · ")
                        .is_some_and(|(head, _)| head == group)
            })
            .filter_map(|m| m.remaining)
            .min_by(f64::total_cmp)
    };
    Windows {
        gemini: [get(GEMINI, 300), get(GEMINI, 10080)],
        shared: [get(SHARED, 300), get(SHARED, 10080)],
    }
}

struct Daemon {
    pid: u32,
    http: Option<u16>,
    https: Option<u16>,
    token: String,
}
impl Daemon {
    fn parse(v: &Value) -> Option<Self> {
        let port = |key: &str| {
            v[key]
                .as_u64()
                .and_then(|n| u16::try_from(n).ok())
                .filter(|n| *n != 0)
        };
        let token = v["csrfToken"].as_str().filter(|s| {
            s.len() <= 512 && !s.is_empty() && s.bytes().all(|b| b.is_ascii_graphic())
        })?;
        let pid = u32::try_from(v["pid"].as_u64()?).ok()?;
        let (http, https) = (port("httpPort"), port("httpsPort"));
        (pid != 0 && (http.is_some() || https.is_some())).then(|| Self {
            pid,
            http,
            https,
            token: token.into(),
        })
    }
}

struct OwnedProcess(HANDLE);
impl Drop for OwnedProcess {
    fn drop(&mut self) {
        let _ = unsafe { CloseHandle(self.0) };
    }
}

fn owned_daemon(pid: u32) -> Option<OwnedProcess> {
    unsafe {
        let (mut current, mut target) = (0, 0);
        ProcessIdToSessionId(GetCurrentProcessId(), &mut current).ok()?;
        ProcessIdToSessionId(pid, &mut target).ok()?;
        if current != target {
            return None;
        }
        let process =
            OwnedProcess(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid).ok()?);
        let mut name = [0u16; 2048];
        let mut len = name.len() as u32;
        QueryFullProcessImageNameW(
            process.0,
            PROCESS_NAME_FORMAT(0),
            PWSTR(name.as_mut_ptr()),
            &mut len,
        )
        .ok()?;
        let name = String::from_utf16_lossy(name.get(..len as usize)?).to_ascii_lowercase();
        let mut parts = name.rsplit('\\');
        let file = parts.next()?;
        let in_antigravity = parts.any(|part| {
            matches!(
                part,
                "antigravity"
                    | "antigravity-ide"
                    | "antigravity ide"
                    | "google antigravity"
                    | "google antigravity ide"
                    | ".antigravity"
                    | "antigravity-cli"
            )
        });
        (in_antigravity
            && (file == "agy.exe"
                || file.starts_with("language_server_") && file.ends_with(".exe")))
        .then_some(process)
    }
}

#[link(name = "iphlpapi")]
extern "system" {
    fn GetExtendedTcpTable(
        table: *mut u32,
        bytes: *mut u32,
        order: i32,
        family: u32,
        class: u32,
        reserved: u32,
    ) -> u32;
}

// Read exact IPv4 loopback listener ownership. An explicit loopback listener takes precedence
// over a wildcard listener; reject any ambiguous owners for the destination address.
fn listener_pid(rows: &[u32], port: u16) -> Option<u32> {
    let (&count, data) = rows.split_first()?;
    let mut exact = None;
    let mut wildcard = None;
    for row in data
        .get(..(count as usize).checked_mul(6)?)?
        .chunks_exact(6)
    {
        if u16::from_be(row[2] as u16) != port {
            continue;
        }
        let entry = match row[1].to_ne_bytes() {
            [127, 0, 0, 1] => &mut exact,
            [0, 0, 0, 0] => &mut wildcard,
            _ => continue,
        };
        if entry.is_some_and(|pid| pid != row[5]) {
            return None;
        }
        *entry = Some(row[5]);
    }
    exact.or(wildcard)
}

fn listener(port: u16) -> Option<u32> {
    const AF_INET: u32 = 2;
    const OWNER_PID_LISTENER: u32 = 3;
    const TOO_SMALL: u32 = 122;
    let mut bytes = 0;
    let rc = unsafe {
        GetExtendedTcpTable(
            std::ptr::null_mut(),
            &mut bytes,
            0,
            AF_INET,
            OWNER_PID_LISTENER,
            0,
        )
    };
    if rc != TOO_SMALL {
        return None;
    }
    for _ in 0..3 {
        if !(4..=1024 * 1024).contains(&bytes) {
            return None;
        }
        let mut data = vec![0u32; (bytes as usize).div_ceil(4)];
        let rc = unsafe {
            GetExtendedTcpTable(
                data.as_mut_ptr(),
                &mut bytes,
                0,
                AF_INET,
                OWNER_PID_LISTENER,
                0,
            )
        };
        match rc {
            0 => return listener_pid(data.get(..bytes as usize / 4)?, port),
            TOO_SMALL => (),
            _ => return None,
        }
    }
    None
}

pub(super) fn read(now: i64, cancelled: Arc<AtomicBool>) -> Reading {
    let mut reading = Reading::blank("antigravity-local", ID, "Antigravity", now);
    reading.status = "等待 Antigravity 本地额度服务".into();
    let Some(home) = std::env::var_os("USERPROFILE") else {
        return reading;
    };
    let folder = Path::new(&home).join(".gemini/antigravity/daemon");
    let ctx = RequestContext {
        cancelled,
        deadline: Instant::now() + Duration::from_secs(7),
    };
    let mut files: Vec<_> = std::fs::read_dir(folder)
        .into_iter()
        .flatten()
        .flatten()
        .take(1024)
        .filter(|e| {
            e.file_type().is_ok_and(|t| t.is_file())
                && e.file_name().to_str().is_some_and(|n| {
                    n.strip_prefix("hub_")
                        .and_then(|n| n.strip_suffix(".json"))
                        .is_some_and(|n| n.parse::<u16>().is_ok())
                })
        })
        .collect();
    files.sort_by_cached_key(|e| std::cmp::Reverse(e.metadata().and_then(|m| m.modified()).ok()));
    let mut fallback = Vec::new();
    'discovery: for file in files.into_iter().take(64) {
        if ctx.check().is_err() {
            break;
        }
        let Some(daemon) = sources::read_limit(&file.path(), 16384)
            .and_then(|bytes| serde_json::from_slice(&bytes).ok())
            .and_then(|v| Daemon::parse(&v))
        else {
            continue;
        };
        let Some(_process) = owned_daemon(daemon.pid) else {
            continue;
        };
        for (port, https) in [(daemon.https, true), (daemon.http, false)] {
            let Some(port) = port.filter(|port| listener(*port) == Some(daemon.pid)) else {
                continue;
            };
            if let Ok(value) = antigravity_local_quota(port, https, true, &daemon.token, &ctx) {
                let metrics = parse(&value);
                if metrics.iter().any(|m| m.window.is_some()) {
                    reading.metrics = metrics;
                    break 'discovery;
                }
            }
            if fallback.is_empty() && listener(port) == Some(daemon.pid) {
                if let Ok(value) = antigravity_local_quota(port, https, false, &daemon.token, &ctx)
                {
                    fallback = parse(&value);
                }
            }
        }
    }
    if reading.metrics.is_empty() {
        reading.metrics = fallback;
    }
    if !reading.metrics.is_empty() {
        reading.status = "Antigravity 本地服务".into();
    }
    reading.pick_windows(now);
    reading
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn keeps_gemini_windows_separate_from_shared_claude_gpt_and_argon() {
        let mut r = Reading::blank("local", ID, "Antigravity", 100);
        r.metrics = parse(&json!({"response":{"groups":[
            {"displayName":"Gemini Models","buckets":[
                {"bucketId":"gemini-5h","remainingFraction":0.83,"resetTime":"2026-12-01T04:00:00Z"},
                {"bucketId":"gemini-weekly","window":"7d","remainingFraction":0.61},
                {"bucketId":"gemini-argon-weekly","remainingFraction":0.02,"window":"weekly"},
                {"bucketId":"gemini-5h","remainingFraction":0.01,"disabled":true}]},
            {"displayName":"Claude and GPT models","buckets":[
                {"bucketId":"3p-5h","remainingFraction":0.17},
                {"bucketId":"3p-weekly","remainingFraction":0.0}]}
        ]}}));
        let w = windows(&r, 100);
        assert_eq!(w.count(), 4);
        for (actual, expected) in w
            .gemini
            .into_iter()
            .chain(w.shared)
            .zip([83., 61., 17., 0.])
        {
            assert!((actual.unwrap() - expected).abs() < 1e-6);
        }
        assert!(r
            .metrics
            .iter()
            .any(|m| m.label == "Claude / GPT 共享 · 5 小时"));
        assert_eq!(windows(&r, 2_000_000_000).gemini[0], None);
    }

    #[test]
    fn never_infers_a_window_from_an_older_model_record() {
        let metrics = parse(
            &json!({"userStatus":{"cascadeModelConfigData":{"clientModelConfigs":[
                {"label":"Gemini","quotaInfo":{"remainingFraction":0.5,"resetTime":"2026-12-01T04:00:00Z"}}
            ]}}}),
        );
        assert_eq!(metrics.len(), 1);
        assert_eq!(metrics[0].window, None);
        assert_eq!(metrics[0].remaining, Some(50.));
    }

    #[test]
    fn socket_owner_matches_actual_windows_listener() {
        let socket = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
        let port = socket.local_addr().unwrap().port();
        assert_eq!(listener(port), Some(std::process::id()));
        assert!(owned_daemon(std::process::id()).is_none());
    }

    #[test]
    fn owner_checks_exact_address_and_rejects_conflicts_or_truncated_data() {
        let p = u32::from(1234u16.to_be());
        let exact = u32::from_ne_bytes([127, 0, 0, 1]);
        let external = u32::from_ne_bytes([10, 0, 0, 1]);
        assert_eq!(
            listener_pid(&[2, 2, 0, p, 0, 0, 12, 2, exact, p, 0, 0, 21], 1234),
            Some(21)
        );
        assert_eq!(listener_pid(&[1, 2, external, p, 0, 0, 12], 1234), None);
        assert_eq!(
            listener_pid(&[2, 2, exact, p, 0, 0, 12, 2, exact, p, 0, 0, 21], 1234),
            None
        );
        assert_eq!(listener_pid(&[8, 2, exact, p, 0, 0, 21], 1234), None);
        assert!(Daemon::parse(&json!({"pid":1,"httpPort":42,"csrfToken":"aa\r\nb"})).is_none());
    }
}
