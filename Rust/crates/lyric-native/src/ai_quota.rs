// SPDX-License-Identifier: Apache-2.0
//! Derived from BrimDeck LogReader.cs (Codex), ClaudeUsageHistory.cs and DataLocations.cs.
//! Apache-2.0, see licenses/BrimDeck-Apache-2.0.txt and BrimDeck-NOTICE.txt.
//! Modified: Rust port; read-only local usage only, freshness/file bounds and threshold alerts.
use crate::agent_island::{Activity, Agent};
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::{
    collections::HashSet,
    fs,
    io::{Read, Seek, SeekFrom},
    path::{Path, PathBuf},
    sync::{
        atomic::{AtomicBool, Ordering},
        mpsc, Arc,
    },
    time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};
#[path = "ai_quota_sources.rs"]
pub mod sources;
#[path = "ai_quota_antigravity.rs"]
pub(crate) mod antigravity;
#[path = "ai_quota_codex.rs"]
mod codex;

const MAX_READ: u64 = 2 * 1024 * 1024;
const FRESH: i64 = 6 * 3600;

#[derive(Clone, Copy, Debug, Deserialize, PartialEq, Serialize)]
#[serde(default, rename_all = "camelCase")]
pub struct Settings {
    pub enabled: bool,
    pub codex: bool,
    pub claude: bool,
    pub antigravity: bool,
    pub codex_questions: bool,
    pub five_hour: u8,
    pub weekly: u8,
    #[serde(rename = "relayCurrency")]
    pub relay_unit: RelayUnit,
}
impl Default for Settings {
    fn default() -> Self {
        Self {
            enabled: false,
            codex: false,
            claude: false,
            antigravity: false,
            codex_questions: false,
            five_hour: 20,
            weekly: 10,
            relay_unit: RelayUnit::Usd,
        }
    }
}
impl Settings {
    pub fn from_value(v: &Value) -> Self {
        serde_json::from_value::<Self>(v.clone())
            .ok()
            .filter(Self::valid)
            .unwrap_or_default()
    }
    pub fn valid(&self) -> bool {
        self.five_hour <= 100 && self.weekly <= 100
    }
}
#[derive(Clone, Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Reading {
    id: String,
    pub provider: String,
    name: String,
    status: String,
    plan: String,
    pub five_hour: Option<f64>,
    pub weekly: Option<f64>,
    sampled_at: i64,
    metrics: Vec<Metric>,
}
#[derive(Clone, Debug, Default, Serialize)]
#[serde(rename_all = "camelCase")]
struct Metric {
    label: String,
    value: String,
    reset_at: Option<i64>,
    expires_at: Option<i64>,
    window: Option<u64>,
    remaining: Option<f64>,
    #[serde(skip)]
    relay_money: Option<RelayBalance>,
    #[serde(skip_serializing_if = "Option::is_none")]
    token_quota: Option<TokenQuota>,
}

#[derive(Clone, Copy, Debug, PartialEq, Serialize)]
pub struct TokenQuota {
    pub remaining: u64,
    pub total: u64,
}
impl TokenQuota {
    pub fn compact_label(self) -> String {
        for (size, suffix) in [(1_000_000_000_000_000_000_u64, "E"), (1_000_000_000_000_000, "P"), (1_000_000_000_000, "T"), (1_000_000_000, "B"), (1_000_000, "M"), (1_000, "K")] {
            if self.remaining >= size {
                let whole = self.remaining / size;
                let fraction = (self.remaining % size) / (size / 10);
                return if fraction == 0 { format!("{whole}{suffix} TOKEN") } else { format!("{whole}.{fraction}{suffix} TOKEN") };
            }
        }
        self.remaining_label()
    }
    pub fn remaining_label(self) -> String {
        format!("{} TOKEN", self.remaining)
    }
}

pub const RELAY_WARNING: f64 = 1.;
#[derive(Clone, Copy, Debug, Default, Deserialize, Eq, Hash, PartialEq, Serialize)]
#[serde(rename_all = "UPPERCASE")]
pub enum RelayUnit {
    #[default]
    Usd,
    Cny,
    Points,
}
impl RelayUnit {
    pub const ALL: [Self; 3] = [Self::Usd, Self::Cny, Self::Points];
    pub fn from_unit(unit: &str) -> Option<Self> {
        if unit.eq_ignore_ascii_case("USD") { Some(Self::Usd) }
        else if unit.eq_ignore_ascii_case("CNY") || unit.eq_ignore_ascii_case("RMB") { Some(Self::Cny) }
        else if unit == "积分" || unit.eq_ignore_ascii_case("POINTS") || unit.eq_ignore_ascii_case("POINT") { Some(Self::Points) }
        else { None }
    }
    pub fn code(self) -> &'static str {
        match self { Self::Usd => "USD", Self::Cny => "CNY", Self::Points => "POINTS" }
    }
    pub fn symbol(self) -> &'static str {
        match self { Self::Usd => "US$", Self::Cny => "¥", Self::Points => "" }
    }
}
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct RelayBalance {
    pub amount: f64,
    pub currency: RelayUnit,
    pub key: bool,
}
impl RelayBalance {
    pub fn amount_label(self) -> String {
        let suffix = if self.currency == RelayUnit::Points { " 积分" } else { "" };
        let symbol = self.currency.symbol();
        // Avoid displaying the exact threshold after rounding a below-boundary value.
        if (RELAY_WARNING - 0.005..RELAY_WARNING).contains(&self.amount) {
            format!("< {symbol}{RELAY_WARNING:.2}{suffix}")
        } else {
            format!("{symbol}{:.2}{suffix}", self.amount)
        }
    }
}

impl Reading {
    fn relay_balance(&self, now: i64, currency: RelayUnit) -> Option<RelayBalance> {
        if !(0..=300).contains(&(now - self.sampled_at)) {
            return None;
        }
        self.metrics.iter()
            .filter(|m| m.expires_at.is_none_or(|t| t > now))
            .filter_map(|m| m.relay_money)
            .filter(|m| m.currency == currency)
            .min_by(|a,b| a.amount.total_cmp(&b.amount).then(a.key.cmp(&b.key)))
    }
    pub(crate) fn matches_profile(&self, row: &sources::Profile) -> bool {
        self.id == row.id && self.provider == row.provider
    }
    pub(crate) fn relay_island_summary(&self, at: i64) -> Vec<String> {
        // A launch-bound source may only be read once per session. Keep its
        // last result visible, without treating it as fresh for alerting.
        let mut lines = self.metrics.iter()
            .filter(|m| matches!(m.label.as_str(), "账户余额" | "密钥余额" | "预算余额" | "密钥额度"))
            .filter(|m| m.expires_at.is_none_or(|end| end > at) && m.reset_at.is_none_or(|end| end > at))
            .map(|m| format!("{} {}", m.label, m.value))
            .take(if at.saturating_sub(self.sampled_at) > 300 { 1 } else { 2 })
            .collect::<Vec<_>>();
        if lines.is_empty() {
            lines.push(if self.status == "已连接" { "余额暂不可用".into() } else { self.status.clone() });
        } else if at.saturating_sub(self.sampled_at) > 300 {
            lines.push("上次检测结果".into());
        }
        lines
    }
    pub(crate) fn source_island_summary(&self, at: i64) -> Vec<String> {
        let mut lines = self.metrics.iter()
            .filter(|m| m.expires_at.is_none_or(|end| end > at) && m.reset_at.is_none_or(|end| end > at))
            .map(|m| format!("{} {}", m.label, m.value))
            .take(2).collect::<Vec<_>>();
        if lines.is_empty() { lines.push(self.status.clone()); }
        lines
    }
    pub fn antigravity_windows(&self, at: i64) -> antigravity::Windows { antigravity::windows(self, at) }
    pub fn harness_balances(&self) -> Vec<String> {
        if self.provider != "dsh" { return Vec::new(); }
        self.metrics.iter().filter(|m| m.label == "账户余额").take(2).map(|m| m.value.clone()).collect()
    }
    pub fn zcode_tokens(&self, now: i64) -> Option<TokenQuota> {
        if self.provider != "zcode" { return None; }
        self.metrics.iter()
            .filter(|m| m.reset_at.is_none_or(|at| at > now) && m.expires_at.is_none_or(|at| at > now))
            .find_map(|m| m.token_quota)
    }
    fn blank(id: &str, provider: &str, name: &str, sampled_at: i64) -> Self {
        Self {
            id: id.into(),
            provider: provider.into(),
            name: name.into(),
            sampled_at,
            status: "暂无额度记录".into(),
            plan: String::new(),
            metrics: Vec::new(),
            five_hour: None,
            weekly: None,
        }
    }
    fn pick_windows(&mut self, now: i64) {
        let min_left = |n| {
            self.metrics
                .iter()
                .filter(|m| {
                    m.window == Some(n)
                        && m.reset_at.is_none_or(|r| r > now)
                        && m.expires_at.is_none_or(|e| e > now)
                })
                .filter_map(|m| m.remaining)
                .min_by(f64::total_cmp)
        };
        self.five_hour = min_left(300);
        self.weekly = min_left(10080);
    }
    fn add_local_windows(&mut self) {
        if self.metrics.is_empty() {
            self.metrics = [
                ("5 小时", 300, self.five_hour),
                ("每周", 10080, self.weekly),
            ]
            .into_iter()
            .filter_map(|(label, window, value)| {
                Some(Metric {
                    label: label.into(),
                    value: format!("剩余 {:.1}%", value?),
                    window: Some(window),
                    remaining: value,
                    ..Default::default()
                })
            })
            .collect();
        }
        if !self.metrics.is_empty() {
            self.status = "本机记录".into();
        }
    }
}
pub(crate) fn now() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_secs() as i64
}
fn stamp(v: &Value) -> Option<i64> {
    v.as_i64().or_else(|| {
        chrono::DateTime::parse_from_rfc3339(v.as_str()?)
            .ok()
            .map(|t| t.timestamp())
    })
}
fn fresh(at: i64, now: i64) -> bool {
    (now - FRESH..=now + 300).contains(&at)
}
fn remaining(v: &Value) -> Option<f64> {
    let n = v.as_f64()?;
    n.is_finite().then(|| 100. - n.clamp(0., 100.))
}
fn codex_record(event: &Value, now: i64) -> Option<Reading> {
    let at = stamp(&event["timestamp"])?;
    let p = &event["payload"];
    if !fresh(at, now) || event["type"] != "event_msg" || p["type"] != "token_count" {
        return None;
    }
    let limits = &p["rate_limits"];
    if !matches!(limits["limit_id"].as_str(), None | Some("") | Some("codex")) {
        return None;
    }
    let mut result = Reading::blank("codex-local", "codex", "Codex", at);
    for w in [&limits["primary"], &limits["secondary"]] {
        let reset = stamp(&w["resets_at"]).or_else(|| {
            w["reset_after_seconds"]
                .as_i64()
                .filter(|n| (0..31_536_000).contains(n))
                .map(|n| at + n)
        });
        if reset.is_some_and(|n| n <= now) {
            continue;
        }
        if let (Some(minutes), Some(left)) =
            (w["window_minutes"].as_u64(), remaining(&w["used_percent"]))
        {
            let label = match minutes {
                300 => "5 小时".into(),
                10080 => "每周".into(),
                m => format!("{m} 分钟"),
            };
            result.metrics.push(Metric {
                label,
                value: format!("剩余 {left:.1}%"),
                reset_at: reset,
                window: Some(minutes),
                remaining: Some(left),
                ..Default::default()
            });
        }
    }
    result.pick_windows(now);
    // Retain the newest sample even after its reset, so an older record cannot
    // resurrect an expired window. Unknown windows are never treated as zero.
    limits.is_object().then_some(result)
}
fn claude_history(doc: &Value, now: i64) -> Option<Reading> {
    doc["samples"]
        .as_array()?
        .iter()
        .filter_map(|v| {
            let at = stamp(&v["t"])?;
            if !fresh(at, now) || now - at > 1800 {
                return None;
            } // no reset timestamp in this cache
            let u = &v["u"];
            let (five_hour, weekly) = (remaining(&u["fh"]), remaining(&u["sd"]));
            (five_hour.is_some() || weekly.is_some()).then_some(Reading {
                five_hour,
                weekly,
                ..Reading::blank("claude-local", "claude", "Claude", at)
            })
        })
        .max_by_key(|r| r.sampled_at)
}
fn read_codex_tail(path: &Path, now: i64) -> Option<Reading> {
    let mut f = fs::File::open(path).ok()?;
    let start = f.metadata().ok()?.len().saturating_sub(MAX_READ);
    f.seek(SeekFrom::Start(start)).ok()?;
    let mut bytes = Vec::new();
    f.take(MAX_READ).read_to_end(&mut bytes).ok()?;
    let mut lines = bytes.split(|b| *b == b'\n');
    if start != 0 {
        lines.next();
    }
    lines
        .filter(|line| {
            line.windows(b"rate_limits".len())
                .any(|x| x == b"rate_limits")
        })
        .filter_map(|line| {
            serde_json::from_slice::<Value>(line)
                .ok()
                .and_then(|v| codex_record(&v, now))
        })
        .max_by_key(|r| r.sampled_at)
}
fn subdirs(path: &Path) -> impl Iterator<Item = PathBuf> {
    fs::read_dir(path)
        .into_iter()
        .flatten()
        .flatten()
        .filter(|e| e.file_type().is_ok_and(|t| t.is_dir()))
        .map(|e| e.path())
        .take(256)
}
pub(crate) fn codex_home() -> Option<PathBuf> {
    std::env::var_os("CODEX_HOME")
        .map(PathBuf::from)
        .or_else(|| std::env::var_os("USERPROFILE").map(|p| PathBuf::from(p).join(".codex")))
}
fn samples(settings: Settings, cancel: &AtomicBool) -> Vec<Reading> {
    let now = now();
    let mut out = Vec::new();
    if let Some(home) = settings.codex.then(codex_home).flatten() {
        let mut candidates = Vec::new();
        if let Some(date) = chrono::DateTime::from_timestamp(now, 0) {
            // Include adjacent local-calendar days (session directories are local date).
            for day in -2..=1 {
                let date = date + chrono::TimeDelta::days(day);
                let dir = home
                    .join("sessions")
                    .join(date.format("%Y/%m/%d").to_string());
                for entry in fs::read_dir(dir).into_iter().flatten().flatten().take(4096) {
                    let name = entry.file_name();
                    let name = name.to_string_lossy();
                    if name.starts_with("rollout-")
                        && name.ends_with(".jsonl")
                        && entry.file_type().is_ok_and(|t| t.is_file())
                    {
                        if let Ok(modified) = entry.metadata().and_then(|m| m.modified()) {
                            candidates.push((modified, entry.path()));
                        }
                    }
                }
            }
        }
        candidates.sort_unstable_by(|a, b| b.0.cmp(&a.0));
        let reading = candidates
            .iter()
            .take(24)
            .filter_map(|(_, p)| read_codex_tail(p, now))
            .max_by_key(|r| r.sampled_at);
        let reading = if reading.as_ref().is_some_and(|r| !r.metrics.is_empty()) {
            reading
        } else {
            codex::read_account(cancel).and_then(|limits| {
                let at = crate::ai_quota::now();
                codex_record(&json!({"timestamp":at,"type":"event_msg","payload":{"type":"token_count","rate_limits":limits}}), at)
            }).or(reading)
        };
        if let Some(reading) = reading {
            out.push(reading);
        }
    }
    let mut profiles = Vec::new();
    if settings.claude {
    if let Some(dir) = std::env::var_os("APPDATA") {
        profiles.push(PathBuf::from(dir).join("Claude"));
    }
    if let Some(dir) = std::env::var_os("LOCALAPPDATA").map(PathBuf::from) {
        profiles
            .extend(subdirs(&dir.join("Claude-Data")).filter(|p| p.join("config.json").is_file()));
        profiles.extend(
            subdirs(&dir.join("Packages"))
                .filter(|p| {
                    p.file_name().is_some_and(|n| {
                        n.to_string_lossy().starts_with("Claude_")
                            || n.to_string_lossy().starts_with("AnthropicPBC.Claude_")
                    })
                })
                .map(|p| p.join("LocalCache/Roaming/Claude")),
        );
    }
    if let Some(r) = profiles
        .iter()
        .filter_map(|profile| {
            if !profile.join("config.json").is_file()
                && fs::read_dir(profile)
                    .into_iter()
                    .flatten()
                    .flatten()
                    .any(|e| {
                        e.file_name()
                            .to_string_lossy()
                            .starts_with(".user-data-left.")
                    })
            {
                return None;
            }
            let p = profile.join("plan-usage-history.json");
            let f = fs::File::open(p).ok()?;
            if f.metadata().ok()?.len() > MAX_READ {
                return None;
            }
            let doc = serde_json::from_reader(f.take(MAX_READ)).ok()?;
            claude_history(&doc, now)
        })
        .max_by_key(|r| r.sampled_at)
    {
        out.push(r);
    }
    }
    for record in &mut out {
        record.add_local_windows();
    }
    for (code, name, enabled) in [("codex", "Codex", settings.codex), ("claude", "Claude", settings.claude)] {
        if enabled && !out.iter().any(|r| r.provider == code) {
            out.push(Reading::blank(&format!("{code}-local"), code, name, now));
        }
    }
    out
}
#[derive(Default)]
struct RefreshSchedule {
    active: Activity,
    started: Activity,
    last_periodic: Option<Instant>,
    antigravity_attempt: Option<Instant>,
    antigravity_tries: u8,
    manual: bool,
}
impl RefreshSchedule {
    fn observe(&mut self, activity: Option<Activity>) {
        if let Some(activity) = activity {
            let i = crate::agent_island::Agent::Antigravity.index();
            if activity[i] != self.active[i] {
                self.antigravity_attempt = None;
                self.antigravity_tries = 0;
            }
            for (i, running) in activity.into_iter().enumerate() {
                // A failed scan does not imply a stop. Discard a queued launch
                // only when a successful scan confirms the process has exited.
                self.started[i] = running && (self.started[i] || !self.active[i]);
                self.active[i] = running;
            }
        }
    }
    fn antigravity_due(&self, periodic: bool, have_windows: bool) -> bool {
        let i = crate::agent_island::Agent::Antigravity.index();
        let startup_retry = !have_windows && self.antigravity_tries < 3
            && self.antigravity_attempt.is_some_and(|t| t.elapsed() >= Duration::from_secs(8));
        self.active[i] && (periodic || self.manual || self.started[i] || startup_retry)
    }
    fn includes(&self, row: &sources::Profile, periodic: bool, observed: bool) -> bool {
        self.manual || row.island_agent().map_or(periodic, |agent| {
            observed && self.active[agent.index()] && (self.started[agent.index()] || periodic && !row.is_relay())
        })
    }
}

#[derive(Default)]
pub struct Monitor {
    rx: Option<mpsc::Receiver<Vec<Reading>>>,
    schedule: RefreshSchedule,
    readings: Vec<Reading>,
    cancel: Option<Arc<AtomicBool>>,
    changed_sources: HashSet<String>,
    invalidated: HashSet<String>,
    ended: Vec<String>,
    local_due: bool,
    antigravity_due: bool,
    announced: std::collections::HashMap<String, [bool; 2]>,
    relay_announced: std::collections::HashMap<String, [bool; 3]>,
}
impl Drop for Monitor {
    fn drop(&mut self) -> () {
        if let Some(signal) = &self.cancel {
            signal.store(true, Ordering::Release);
        }
    }
}
impl Monitor {
    pub fn readings(&self) -> &[Reading] {
        &self.readings
    }
    pub fn refresh_soon(&mut self) {
        self.schedule.manual = true;
    }
    pub fn reset_quota_thresholds(&mut self) {
        self.announced.clear();
    }
    fn discard_reading(&mut self, id: &str) {
        self.readings.retain(|r| r.id != id);
        self.announced.remove(id);
        self.relay_announced.remove(id);
        if self.rx.is_some() { self.invalidated.insert(id.into()); }
    }
    pub fn source_changed(&mut self, id: &str, present: bool) {
        self.discard_reading(id);
        if present { self.changed_sources.insert(id.into()); }
        else { self.changed_sources.remove(id); }
    }
    pub fn local_changed(&mut self, before: Settings, next: Settings) {
        for (id, was, on) in [("codex-local", before.codex, next.codex), ("claude-local", before.claude, next.claude)] {
            if was != on {
                self.discard_reading(id);
                self.local_due |= on;
            }
        }
        if before.antigravity != next.antigravity {
            self.discard_reading("antigravity-local");
            self.antigravity_due = next.antigravity;
            self.schedule.antigravity_tries = 0;
            self.schedule.antigravity_attempt = None;
        }
    }
    pub fn take_ended(&mut self) -> Vec<String> { std::mem::take(&mut self.ended) }
    pub fn state(monitor: Option<&Self>, s: Settings, registered: &Value) -> Value {
        let rows = profiles(registered);
        let mut readings = monitor.map_or_else(Vec::new, |m| m.readings.clone());
        if s.enabled {
            for row in &rows {
                if let Some(agent) = row.island_agent().filter(|_| !readings.iter().any(|r| r.id == row.id)) {
                    let mut reading = Reading::blank(&row.id, &row.provider, row.display_name(), now());
                    reading.status = if monitor.is_some_and(|m| m.schedule.active[agent.index()]) { if row.is_relay() { "等待余额检测" } else { "等待额度检测" }.into() }
                        else { format!("等待 {} 启动", agent.name()) };
                    readings.push(reading);
                }
            }
        }
        json!({"settings":s,"readings":readings,"pending":monitor.is_some_and(|m| m.rx.is_some()),"nativeSources":true,"catalog":sources::catalog(),"profiles":rows})
    }
    pub fn poll(
        &mut self,
        settings: Settings,
        can_show: bool,
        registered: &[sources::Profile],
        data: &Path,
        activity: Option<Activity>,
    ) -> Vec<crate::capsule_alert::Alert> {
        if !settings.enabled {
            return Vec::new();
        }
        let previous = self.schedule.active;
        self.schedule.observe(activity);
        let stopped = |agent: Agent, active: Activity| previous[agent.index()] && !active[agent.index()];
        for row in registered {
            if row.island_agent().is_some_and(|a| stopped(a, self.schedule.active)) {
                self.discard_reading(&row.id);
                self.ended.push(row.id.clone());
            }
        }
        if stopped(Agent::Antigravity, self.schedule.active) {
            self.discard_reading("antigravity-local");
            self.ended.push("antigravity-local".into());
        }
        if let Some(rx) = &self.rx {
            match rx.try_recv() {
                Ok(values) => {
                    self.rx = None;
                    self.cancel = None;
                    let invalidated = std::mem::take(&mut self.invalidated);
                    for reading in values {
                        if invalidated.contains(&reading.id) { continue; }
                        if let Some(slot) = self.readings.iter_mut().find(|row| row.id == reading.id) {
                            *slot = reading;
                        } else {
                            self.readings.push(reading);
                        }
                    }
                }
                Err(mpsc::TryRecvError::Empty) => {}
                Err(mpsc::TryRecvError::Disconnected) => {
                    self.rx = None;
                    self.cancel = None;
                    self.invalidated.clear();
                }
            }
        }
        let periodic = self.schedule.last_periodic.is_none_or(|t| t.elapsed() >= Duration::from_secs(60));
        let at = now();
        let antigravity = settings.antigravity && self.schedule.antigravity_due(periodic || self.antigravity_due, self.readings.iter()
            .any(|r| r.provider == antigravity::ID && r.antigravity_windows(at).count() != 0));
        if self.rx.is_none() && (periodic || antigravity || self.local_due || !self.changed_sources.is_empty()
            || self.schedule.manual || (activity.is_some() && self.schedule.started.contains(&true))) {
            let local = (settings.codex || settings.claude) && (periodic || self.schedule.manual || self.local_due || (activity.is_some() && [
                (Agent::Codex, settings.codex), (Agent::Claude, settings.claude),
            ].into_iter().any(|(agent, on)| on && self.schedule.started[agent.index()])));
            let rows = registered.iter()
                .filter(|row| self.schedule.includes(row, periodic, activity.is_some()) ||
                    (self.changed_sources.contains(&row.id) && row.island_agent().is_none_or(|a| {
                        activity.is_some() && self.schedule.active[a.index()]
                    })))
                .cloned()
                .collect::<Vec<_>>();
            if local || antigravity || !rows.is_empty() {
                let (tx, rx) = mpsc::channel();
                let data = data.to_path_buf();
                let cancel = Arc::new(AtomicBool::new(false));
                self.cancel = Some(cancel.clone());
                if std::thread::Builder::new()
                    .name("quota-native".into())
                    .spawn(move || {
                        if cancel.load(Ordering::Acquire) { return; }
                        let mut values = if local { samples(settings, &cancel) } else { Vec::new() };
                        if cancel.load(Ordering::Acquire) { return; }
                        std::thread::scope(|scope| {
                            let local_antigravity = antigravity.then(|| {
                                let cancel = cancel.clone();
                                scope.spawn(move || antigravity::read(now(), cancel))
                            });
                            let workers = rows
                                .iter()
                                .map(|row| {
                                    let data = &data;
                                    let cancel = cancel.clone();
                                    scope.spawn(move || sources::read(row, data, now(), cancel))
                                })
                                .collect::<Vec<_>>();
                            values.extend(workers.into_iter().filter_map(|worker| worker.join().ok()));
                            if let Some(reading) = local_antigravity.and_then(|w| w.join().ok()) {
                                values.push(reading);
                            }
                        });
                        let _ = tx.send(values);
                    })
                    .is_ok()
                {
                    self.rx = Some(rx);
                    if periodic || self.schedule.manual { self.schedule.last_periodic = Some(Instant::now()); }
                    if antigravity {
                        self.schedule.antigravity_attempt = Some(Instant::now());
                        self.schedule.antigravity_tries = self.schedule.antigravity_tries.saturating_add(1);
                    }
                    self.schedule.manual = false;
                    self.local_due = false;
                    if antigravity { self.antigravity_due = false; }
                    if activity.is_some() { self.schedule.started.fill(false); self.changed_sources.clear(); }
                    else { self.changed_sources.retain(|id| registered.iter().any(|r| r.id == *id && r.island_agent().is_some())); }
                }
            } else {
                if periodic { self.schedule.last_periodic = Some(Instant::now()); }
                self.local_due = false;
                self.schedule.manual = false;
                if activity.is_some() {
                    // No bound source matched this launch. Do not retry every frame.
                    self.schedule.started.fill(false);
                    self.changed_sources.clear();
                }
            }
        }
        let mut out = Vec::new();
        let at = now();
        for reading in &mut self.readings {
            if !reading.metrics.is_empty() {
                reading.metrics.retain(|m| m.token_quota.is_none() || (m.reset_at.is_none_or(|reset| reset > at) && m.expires_at.is_none_or(|expires| expires > at)));
                reading.pick_windows(at);
            }
            // A late reply from a bound source never raises an alert after its host has closed.
            if registered.iter().find(|row| reading.matches_profile(row)).and_then(|r| r.island_agent())
                .is_some_and(|a| !self.schedule.active[a.index()]) { continue; }
            let warned = self
                .announced
                .entry(reading.id.clone())
                .or_insert([false; 2]);
            let changed = threshold_edges(
                warned,
                [reading.five_hour, reading.weekly],
                [settings.five_hour, settings.weekly],
                can_show,
            );
            for (index, currency) in RelayUnit::ALL.into_iter().enumerate() {
                let Some(balance) = reading.relay_balance(at, currency) else { continue; };
                let warned = &mut self.relay_announced.entry(reading.id.clone()).or_default()[index];
                if relay_warning_edge(warned, Some(balance.amount), can_show && settings.relay_unit == currency) {
                    out.push(crate::capsule_alert::Alert::relay_balance(&reading.id, &reading.name, balance));
                }
            }
            if changed {
                out.push(crate::capsule_alert::Alert::quota(
                    &reading.id,
                    &reading.name,
                    [reading.five_hour, reading.weekly],
                    [settings.five_hour, settings.weekly],
                ));
            }
        }
        out
    }
}
pub fn profiles(v: &Value) -> Vec<sources::Profile> {
    let mut seen = std::collections::HashSet::new();
    v.as_array()
        .into_iter()
        .flatten()
        .take(16)
        .filter_map(|v| serde_json::from_value::<sources::Profile>(v.clone()).ok())
        .filter(|r| r.valid() && seen.insert(r.id.clone()))
        .collect()
}
fn relay_warning_edge(warned: &mut bool, balance: Option<f64>, can_show: bool) -> bool {
    let Some(amount) = balance.filter(|n| n.is_finite()) else { return false; };
    let low = amount < RELAY_WARNING;
    let trigger = low && !*warned && can_show;
    if !low || can_show { *warned = low; }
    trigger
}
fn threshold_edges(
    warned: &mut [bool; 2],
    remaining: [Option<f64>; 2],
    thresholds: [u8; 2],
    show: bool,
) -> bool {
    let mut changed = false;
    for i in 0..2 {
        if let Some(value) = remaining[i] {
            let low = value < f64::from(thresholds[i]);
            changed |= low && !warned[i] && show;
            if !low || show {
                warned[i] = low;
            }
        }
    }
    changed
}
#[cfg(test)]
mod tests {
    use super::*;
    use crate::agent_island::Agent;

    #[test]
    fn relay_island_displays_actual_balances_without_confusing_usage_and_expiry() {
        let mut reading = Reading::blank("relay", "sub2api", "Relay", 100);
        reading.status = "已连接".into();
        reading.metrics = vec![
            Metric { label: "今日扣费".into(), value: "$1".into(), ..Default::default() },
            Metric { label: "账户余额".into(), value: "0 积分".into(), ..Default::default() },
            Metric { label: "密钥余额".into(), value: "$4.20".into(), expires_at: Some(150), ..Default::default() },
        ];
        assert_eq!(reading.relay_island_summary(100), ["账户余额 0 积分", "密钥余额 $4.20"]);
        assert_eq!(reading.relay_island_summary(150), ["账户余额 0 积分"]);
        assert_eq!(reading.relay_island_summary(401), ["账户余额 0 积分", "上次检测结果"]);
        reading.metrics.clear();
        reading.status = "凭据无效或访问受限".into();
        assert_eq!(reading.relay_island_summary(100), ["凭据无效或访问受限"]);
    }
    #[test]
    fn relay_agent_start_is_scoped_to_its_binding_and_never_on_periodic_ticks() {
        let mut schedule = RefreshSchedule::default();
        let profile = |agent| sources::Profile {
            id: "0123456789abcdef0123456789abcdef".into(), provider: "sub2api".into(),
            site: "https://relay.example".into(), name: String::new(), agent,
        };
        let bound = profile(Some(Agent::Harness));
        let other = profile(Some(Agent::Cursor));
        let periodic = profile(None);
        let mut active = Activity::default();
        schedule.observe(Some(active));
        assert!(schedule.includes(&periodic, true, true));
        assert!(!schedule.includes(&bound, true, true));
        active[Agent::Harness.index()] = true;
        schedule.observe(Some(active));
        assert!(schedule.includes(&bound, false, true));
        assert!(!schedule.includes(&other, true, true));
        assert!(!schedule.includes(&periodic, false, true));
        schedule.observe(None);
        assert!(!schedule.includes(&bound, false, false));
        schedule.observe(Some(active)); // Preserve the edge while another batch is busy.
        assert!(schedule.includes(&bound, false, true));
        schedule.started.fill(false);
        schedule.observe(Some(active));
        assert!(!schedule.includes(&bound, true, true));
        active.fill(false);
        schedule.observe(Some(active));
        active[Agent::Harness.index()] = true;
        schedule.observe(Some(active));
        assert!(schedule.includes(&bound, false, true));
        active.fill(false);
        schedule.observe(Some(active));
        assert!(!schedule.includes(&bound, false, true));
        schedule.manual = true;
        assert!(schedule.includes(&bound, false, false));
    }

    #[test]
    fn antigravity_refreshes_on_launch_then_retries_until_its_service_is_ready() {
        let mut schedule = RefreshSchedule::default();
        let mut active = Activity::default();
        assert!(!schedule.antigravity_due(true, false));
        active[Agent::Antigravity.index()] = true;
        schedule.observe(Some(active));
        assert!(schedule.antigravity_due(false, false));
        schedule.started.fill(false);
        schedule.antigravity_attempt = Some(Instant::now() - Duration::from_secs(9));
        schedule.antigravity_tries = 1;
        assert!(!schedule.antigravity_due(false, true));
        assert!(schedule.antigravity_due(false, false));
        schedule.antigravity_tries = 3;
        assert!(!schedule.antigravity_due(false, false));
        assert!(schedule.antigravity_due(true, false));
        schedule.observe(Some(Activity::default()));
        assert!(!schedule.antigravity_due(true, false));
    }

    #[test]
    fn source_agent_binding_is_backward_compatible_and_excludes_builtin_sources() {
        let mut v = json!({"id":"0123456789abcdef0123456789abcdef", "provider":"sub2api", "site":"https://relay.example"});
        let row: sources::Profile = serde_json::from_value(v.clone()).unwrap();
        assert!(row.valid() && row.agent.is_none());
        v["agent"] = json!("dsh");
        let row: sources::Profile = serde_json::from_value(v.clone()).unwrap();
        assert!(row.valid() && row.agent == Some(Agent::Harness));
        v["provider"] = json!("deepseek");
        v["site"] = json!("");
        assert!(serde_json::from_value::<sources::Profile>(v.clone()).unwrap().valid());
        v["agent"] = json!("antigravity");
        assert!(serde_json::from_value::<sources::Profile>(v.clone()).unwrap().valid());
        v["provider"] = json!("codex");
        assert!(!serde_json::from_value::<sources::Profile>(v.clone()).unwrap().valid());
        v["provider"] = json!("sub2api");
        v["site"] = json!("https://relay.example");
        let row: sources::Profile = serde_json::from_value(v).unwrap();
        assert!(row.valid() && row.agent == Some(Agent::Antigravity));
    }
    #[test]
    fn relay_unit_defaults_to_usd_and_formats_the_selected_unit() {
        assert_eq!(Settings::from_value(&json!({"enabled":true,"weekly":12})).relay_unit, RelayUnit::Usd);
        let cny = Settings::from_value(&json!({"relayCurrency":"CNY"}));
        assert_eq!(cny.relay_unit, RelayUnit::Cny);
        assert_eq!(json!(cny)["relayCurrency"], "CNY");
        assert!(serde_json::from_value::<Settings>(json!({"relayCurrency":"EUR"})).is_err());
        let balance = |amount, currency| RelayBalance { amount, currency, key: false };
        assert_eq!(balance(0.72, RelayUnit::Usd).amount_label(), "US$0.72");
        assert_eq!(balance(0.68, RelayUnit::Cny).amount_label(), "¥0.68");
        assert_eq!(balance(0.999, RelayUnit::Cny).amount_label(), "< ¥1.00");
        assert_eq!(balance(0.77, RelayUnit::Points).amount_label(), "0.77 积分");
        assert_eq!(Settings::from_value(&json!({"relayCurrency":"POINTS"})).relay_unit, RelayUnit::Points);
        assert!(RelayUnit::from_unit("TOKEN").is_none());
        assert!(RelayUnit::from_unit("credits").is_none());
    }
    #[test]
    fn relay_warning_edges_ignore_missing_and_rearm_after_recharge() {
        let mut warned = false;
        for amount in [None, Some(f64::NAN), Some(1.), Some(1.23)] {
            assert!(!relay_warning_edge(&mut warned, amount, true));
        }
        assert!(!relay_warning_edge(&mut warned, Some(0.999), false));
        assert!(relay_warning_edge(&mut warned, Some(0.999), true));
        for amount in [Some(0.), None, Some(-0.01)] {
            assert!(!relay_warning_edge(&mut warned, amount, true));
            assert!(warned);
        }
        assert!(!relay_warning_edge(&mut warned, Some(1.), false));
        assert!(relay_warning_edge(&mut warned, Some(0.47), true));
    }
    #[test]
    fn window_duration_controls_classification_and_expired_is_not_zero() {
        let event = json!({"timestamp":1200,"type":"event_msg","payload":{"type":"token_count","rate_limits":{
            "primary":{"window_minutes":10080,"used_percent":92,"resets_at":2000},
            "secondary":{"window_minutes":300,"used_percent":99,"resets_at":1201}}}});
        let r = codex_record(&event, 1500).unwrap();
        assert_eq!(r.weekly, Some(8.));
        assert_eq!(r.five_hour, None);
    }
    #[test]
    fn strictly_below_and_only_one_per_crossing() {
        let mut warned = [false; 2];
        let limits = [20, 10];
        assert!(!threshold_edges(
            &mut warned,
            [Some(20.), Some(10.)],
            limits,
            true
        ));
        assert!(threshold_edges(
            &mut warned,
            [Some(19.), Some(10.)],
            limits,
            true
        ));
        assert!(!threshold_edges(&mut warned, [None, None], limits, true));
        assert!(!threshold_edges(
            &mut warned,
            [Some(19.), Some(10.)],
            limits,
            true
        ));
        assert!(threshold_edges(
            &mut warned,
            [Some(19.), Some(9.)],
            limits,
            true
        ));
    }
}
