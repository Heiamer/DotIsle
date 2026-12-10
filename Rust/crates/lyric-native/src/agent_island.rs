//! Native activity state and shared geometry for the AI quota island.
use crate::{ai_quota::{sources::Profile, Reading}, layout::Rect};
use std::{
    collections::{BTreeMap, HashSet},
    sync::{Arc, mpsc, atomic::{AtomicBool, Ordering}},
    time::{Duration, Instant},
};

pub const ID: &str = "agent-quota";
pub const KIND: u8 = 6;
pub const COLLAPSE: i32 = 1700;
pub const PREV: i32 = 1701;
pub const NEXT: i32 = 1702;
pub const CUSTOM: i32 = 1703;
pub const SEND: i32 = 1704;
pub const QUOTA_PREV: i32 = 1705;
pub const QUOTA_NEXT: i32 = 1706;
pub const OPTION: i32 = 1720;
const QUOTA_PAGE_SIZE: usize = 2;
pub const OPTIONS: usize = 4;

#[derive(Clone, Copy, Debug, Eq, PartialEq, serde::Deserialize, serde::Serialize)]
#[serde(rename_all = "lowercase")]
pub enum Agent {
    Codex,
    Claude,
    ZCode,
    Cursor,
    #[serde(rename = "dsh")]
    Harness,
    Antigravity,
    #[serde(rename = "grokbot")]
    GrokBot,
    #[serde(rename = "kimi")]
    Kimi,
    #[serde(rename = "opencode")]
    OpenCode,
    #[serde(rename = "codeagent")]
    CodeAgent,
    #[serde(rename = "commandcode")]
    CommandCode,
    #[serde(rename = "workbuddy")]
    WorkBuddy,
    #[serde(rename = "workbuddy-ai")]
    WorkBuddyAi,
    #[serde(rename = "mimo")]
    MiMo,
    #[serde(rename = "qoder")]
    Qoder,
    #[serde(rename = "qoder-cn")]
    QoderCn,
    #[serde(rename = "qwenwork")]
    QwenWork,
    #[serde(rename = "qwenwork-cn")]
    QwenWorkCn,
    #[serde(rename = "trae")]
    Trae,
    #[serde(rename = "trae-cn")]
    TraeCn,
    #[serde(rename = "doubao")]
    Doubao,
    #[serde(rename = "dola")]
    Dola,
}
const AGENT_COUNT: usize = Agent::ALL.len();
pub type Activity = [bool; AGENT_COUNT];
impl Agent {
    pub const ALL: [Self; 22] = [Self::Codex, Self::Claude, Self::ZCode, Self::Cursor, Self::Harness, Self::Antigravity,
        Self::GrokBot, Self::Kimi, Self::OpenCode, Self::CodeAgent, Self::CommandCode, Self::WorkBuddy, Self::WorkBuddyAi, Self::MiMo, Self::Qoder, Self::QoderCn, Self::QwenWork, Self::QwenWorkCn, Self::Trae, Self::TraeCn, Self::Doubao, Self::Dola];
    pub(crate) fn index(self) -> usize {
        self as usize
    }
    pub fn name(self) -> &'static str {
        match self {
            Self::Codex => "Codex",
            Self::Claude => "Claude",
            Self::ZCode => "ZCode",
            Self::Cursor => "Cursor",
            Self::Harness => "DeepSeek Harness",
            Self::Antigravity => "Antigravity",
            Self::GrokBot => "Grok Bot",
            Self::Kimi => "Kimi Code",
            Self::OpenCode => "OpenCode",
            Self::CodeAgent => "CodeAgent",
            Self::CommandCode => "Command Code",
            Self::WorkBuddy => "WorkBuddy",
            Self::WorkBuddyAi => "WorkBuddy AI",
            Self::MiMo => "Xiaomi MiMo",
            Self::Qoder => "Qoder",
            Self::QoderCn => "Qoder CN",
            Self::QwenWork => "QwenWork",
            Self::QwenWorkCn => "千问办公",
            Self::Trae => "TRAE",
            Self::TraeCn => "TRAE CN",
            Self::Doubao => "豆包",
            Self::Dola => "Dola",
        }
    }
    fn provider(self) -> &'static str {
        match self {
            Self::Codex => "codex",
            Self::Claude => "claude",
            Self::ZCode => "zcode",
            Self::Cursor => "cursor",
            Self::Harness => "dsh",
            Self::Antigravity => "antigravity",
            Self::GrokBot => "grokbot",
            Self::Kimi => "kimi",
            Self::OpenCode => "opencode",
            Self::CodeAgent => "codeagent",
            Self::CommandCode => "commandcode",
            Self::WorkBuddy => "workbuddy",
            Self::WorkBuddyAi => "workbuddy-ai",
            Self::MiMo => "mimo",
            Self::Qoder => "qoder",
            Self::QoderCn => "qoder-cn",
            Self::QwenWork => "qwenwork",
            Self::QwenWorkCn => "qwenwork-cn",
            Self::Trae => "trae",
            Self::TraeCn => "trae-cn",
            Self::Doubao => "doubao",
            Self::Dola => "dola",
        }
    }
    pub(crate) fn desktop_source(id: &str) -> Option<Self> {
        match id {
            "zcode" => Some(Self::ZCode),
            "cursor" => Some(Self::Cursor),
            "dsh" => Some(Self::Harness),
            "grokbot" => Some(Self::GrokBot),
            "kimi" => Some(Self::Kimi),
            "opencode" => Some(Self::OpenCode),
            "codeagent" => Some(Self::CodeAgent),
            "commandcode" => Some(Self::CommandCode),
            "workbuddy" => Some(Self::WorkBuddy),
            "workbuddy-ai" => Some(Self::WorkBuddyAi),
            "mimo" => Some(Self::MiMo),
            "qoder" => Some(Self::Qoder),
            "qoder-cn" => Some(Self::QoderCn),
            "qwenwork" => Some(Self::QwenWork),
            "qwenwork-cn" => Some(Self::QwenWorkCn),
            "trae" => Some(Self::Trae),
            "trae-cn" => Some(Self::TraeCn),
            "doubao" => Some(Self::Doubao),
            "dola" => Some(Self::Dola),
            "mimo-linked" => Some(Self::MiMo),
            _ => None,
        }
    }
    pub fn process(name: &str) -> Option<Self> {
        match name.to_ascii_lowercase().as_str() {
            "codex.exe"
            | "codex"
            | "codex-cli.exe"
            | "codex-x86_64-pc-windows-msvc.exe"
            | "codex-aarch64-pc-windows-msvc.exe" => Some(Self::Codex),
            "claude.exe" | "claude" | "claude-code.exe" => Some(Self::Claude),
            "zcode.exe" | "zcode" => Some(Self::ZCode),
            "cursor.exe" => Some(Self::Cursor),
            "antigravity.exe" | "antigravity-ide.exe" | "antigravity ide.exe" => Some(Self::Antigravity),
            "grok bot.exe" | "grokbot.exe" => Some(Self::GrokBot),
            "kimi.exe" | "kimi-code.exe" | "kimi code.exe" => Some(Self::Kimi),
            "opencode.exe" | "opencode-desktop.exe" => Some(Self::OpenCode),
            "codeagent.exe" | "codeagent3.exe" | "codeagent desktop.exe" => Some(Self::CodeAgent),
            "commandcode.exe" | "command code.exe" => Some(Self::CommandCode),
            "workbuddy.exe" => Some(Self::WorkBuddy),
            "workbuddy-ai.exe" | "workbuddy ai.exe" => Some(Self::WorkBuddyAi),
            "xiaomi mimo.exe" | "mimo.exe" => Some(Self::MiMo),
            "qoder.exe" => Some(Self::Qoder),
            "qoder cn.exe" | "qoder-cn.exe" => Some(Self::QoderCn),
            "qwenwork.exe" => Some(Self::QwenWork),
            "qwenworkcn.exe" | "千问办公.exe" => Some(Self::QwenWorkCn),
            "trae.exe" => Some(Self::Trae),
            "trae cn.exe" | "trae-cn.exe" => Some(Self::TraeCn),
            "doubao.exe" | "豆包.exe" => Some(Self::Doubao),
            "dola.exe" => Some(Self::Dola),
            "deepseek harness.exe" | "deepseek-harness.exe" => Some(Self::Harness),
            _ => None,
        }
    }
}
#[derive(Clone, Debug, PartialEq)]
pub enum TileKind {
    Agent(Agent),
    Source { id: String, name: String, trigger: Option<Agent>, balance: bool },
}
#[derive(Clone, Debug, PartialEq)]
pub struct Tile {
    pub kind: TileKind,
    pub hour: Option<f64>,
    pub week: Option<f64>,
    pub wallet: Vec<String>,
    pub token_quota: Option<crate::ai_quota::TokenQuota>,
    pub antigravity: Option<crate::ai_quota::antigravity::Windows>,
}
impl Tile {
    pub fn agent(&self) -> Option<Agent> {
        match self.kind { TileKind::Agent(agent) => Some(agent), TileKind::Source { .. } => None }
    }
    pub fn title(&self) -> &str {
        match &self.kind { TileKind::Agent(agent) => agent.name(), TileKind::Source { name, .. } => name }
    }
    pub fn is_source(&self) -> bool { matches!(self.kind, TileKind::Source { .. }) }
    pub fn is_relay(&self) -> bool { matches!(self.kind, TileKind::Source { balance: true, .. }) }
    pub fn relay_trigger(&self) -> Option<Agent> {
        match self.kind { TileKind::Source { trigger, .. } => trigger, _ => None }
    }
    fn same_source(&self, old: &Self) -> bool {
        match (&self.kind, &old.kind) {
            (TileKind::Agent(a), TileKind::Agent(b)) => a == b,
            (TileKind::Source { id: a, trigger: at, .. }, TileKind::Source { id: b, trigger: bt, .. }) => a == b && at == bt,
            _ => false,
        }
    }
    fn source(row: &Profile, reading: Option<&Reading>, at: i64) -> Self {
        let balance = row.is_relay();
        Self {
            kind: TileKind::Source { id: row.id.clone(), name: row.display_name().into(), trigger: row.island_agent(), balance },
            hour: reading.and_then(|r| r.five_hour), week: reading.and_then(|r| r.weekly),
            wallet: reading.map(|r| if balance { r.relay_island_summary(at) } else { r.source_island_summary(at) })
                .unwrap_or_else(|| vec![if balance { "等待余额检测" } else { "等待额度检测" }.into()]),
            token_quota: reading.and_then(|r| r.zcode_tokens(at)),
            antigravity: None,
        }
    }
    pub fn fallback_tokens(&self) -> Option<crate::ai_quota::TokenQuota> {
        if self.hour.is_none() && self.week.is_none() {
            self.token_quota
        } else {
            None
        }
    }

    fn new(agent: Agent, quota: Option<&Reading>, at: i64) -> Self {
        let antigravity = (agent == Agent::Antigravity).then(|| quota.map(|q| q.antigravity_windows(at)).unwrap_or_default());
        let [hour, week] = antigravity.map_or_else(|| [quota.and_then(|q| q.five_hour), quota.and_then(|q| q.weekly)], |w| w.gemini);
        let wallet = if antigravity.is_some_and(|windows| windows.count() == 0) {
            quota.map(|reading| reading.source_island_summary(at))
                .unwrap_or_else(|| vec!["等待读取额度".into()])
        } else {
            quota.map(Reading::harness_balances).unwrap_or_default()
        };
        Self {
            kind: TileKind::Agent(agent),
            hour,
            week,
            wallet,
            token_quota: quota.and_then(|q| q.zcode_tokens(at)),
            antigravity,
        }
    }
}
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct Question {
    pub id: String,
    pub text: String,
    pub labels: Vec<String>,
    pub custom: bool,
    pub multi: bool,
}
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct Prompt {
    // The token is generated locally. It never grants access through settings IPC.
    pub token: u64,
    pub questions: Vec<Question>,
}
#[derive(Clone, Debug)]
pub struct Submission {
    pub token: u64,
    pub answers: BTreeMap<String, Vec<String>>,
}

#[derive(Default)]
pub struct View {
    pub tiles: Vec<Tile>,
    pub prompt: Option<Prompt>,
    pub page: usize,
    quota_page: usize,
    pub editing: bool,
    pub draft: Vec<u16>,
    pub sending: bool,
    pub feedback: &'static str,
    answers: BTreeMap<String, Vec<String>>,
}
pub const MAX_COMPACT_WIDTH: f64 = 584.;
pub fn tile_rect(card: Rect, i: usize, count: usize) -> Rect {
    let columns = if count == 1 { 1 } else { 2 };
    let gap = 10.;
    let width = (card.w - 36. - (columns - 1) as f64 * gap) / columns as f64;
    Rect::new(
        card.x + 18. + (i % columns) as f64 * (width + gap),
        card.y + 40. + (i / columns) as f64 * (78. + gap),
        width,
        78.,
    )
}

impl View {
    pub fn visible_tiles(&self) -> &[Tile] {
        let start = (self.quota_page * QUOTA_PAGE_SIZE).min(self.tiles.len());
        &self.tiles[start..(start + QUOTA_PAGE_SIZE).min(self.tiles.len())]
    }
    pub fn quota_pages(&self) -> usize { self.tiles.len().div_ceil(QUOTA_PAGE_SIZE).max(1) }
    pub fn quota_page(&self) -> usize { self.quota_page }
    pub fn move_quota_page(&mut self, direction: isize) {
        self.quota_page = self.quota_page.saturating_add_signed(direction).min(self.quota_pages() - 1);
    }
    fn replace_tiles(&mut self, tiles: Vec<Tile>) -> (bool, bool) {
        let new_source = tiles.iter().position(|tile| !self.tiles.iter().any(|old| tile.same_source(old)));
        let changed = tiles != self.tiles;
        self.tiles = tiles;
        if let Some(i) = new_source { self.quota_page = i / QUOTA_PAGE_SIZE; }
        self.move_quota_page(0);
        (changed, new_source.is_some())
    }
    pub fn compact_width(&self) -> f64 {
        (136. * self.visible_tiles().len().max(1) as f64 + 16.).min(MAX_COMPACT_WIDTH)
    }
    pub fn question(&self) -> Option<&Question> {
        self.prompt.as_ref()?.questions.get(self.page)
    }
    pub fn answer(&self) -> &[String] {
        self.question()
            .and_then(|q| self.answers.get(&q.id))
            .map_or(&[], Vec::as_slice)
    }
    pub fn set_prompt(&mut self, value: Option<Prompt>) -> bool {
        if self.prompt == value {
            return false;
        }
        self.prompt = value;
        self.page = 0;
        self.editing = false;
        self.draft.clear();
        self.sending = false;
        self.feedback = "";
        self.answers.clear();
        true
    }
    pub fn choose(&mut self, index: usize) {
        if self.sending {
            return;
        }
        let Some(q) = self.question() else {
            return;
        };
        let Some(value) = q.labels.get(index).cloned() else {
            return;
        };
        let (id, multi, labels) = (q.id.clone(), q.multi, q.labels.clone());
        let entry = self.answers.entry(id).or_default();
        if multi {
            entry.retain(|v| labels.contains(v));
            if let Some(i) = entry.iter().position(|v| *v == value) {
                entry.remove(i);
            } else {
                entry.push(value);
            }
        } else {
            *entry = vec![value];
        }
        self.feedback = "";
    }
    pub fn start_edit(&mut self) -> bool {
        let Some(q) = self.question() else {
            return false;
        };
        if self.sending || !q.custom {
            return false;
        }
        self.draft = self
            .answer()
            .iter()
            .find(|s| !q.labels.contains(s))
            .map_or_else(Vec::new, |s| s.encode_utf16().collect());
        self.editing = true;
        self.feedback = "输入后按 Enter 保存，Esc 取消";
        true
    }
    pub fn finish_edit(&mut self, save: bool) {
        if !self.editing {
            return;
        }
        self.editing = false;
        let text = String::from_utf16_lossy(&std::mem::take(&mut self.draft));
        if save && !text.trim().is_empty() {
            if let Some(q) = self.question() {
                self.answers.insert(q.id.clone(), vec![text.trim().into()]);
            }
        }
        self.feedback = "";
    }
    pub fn can_send(&self) -> bool {
        !self.sending
            && !self.editing
            && self.prompt.as_ref().is_some_and(|p| {
                p.questions
                    .iter()
                    .all(|q| self.answers.get(&q.id).is_some_and(|a| !a.is_empty()))
            })
    }
    pub fn submission(&mut self) -> Option<Submission> {
        if !self.can_send() {
            return None;
        }
        let token = self.prompt.as_ref()?.token;
        self.sending = true;
        self.feedback = "正在向原会话发送…";
        Some(Submission {
            token,
            answers: self.answers.clone(),
        })
    }
}
pub fn close(r: Rect) -> Rect {
    Rect::new(r.w - 40., 12., 22., 22.)
}
pub fn option(r: Rect, i: usize) -> Rect {
    let width = (r.w - 44.) / 2.;
    Rect::new(18. + (i % 2) as f64 * (width + 8.), 66. + (i / 2) as f64 * 22., width, 20.)
}
pub fn custom(r: Rect) -> Rect {
    Rect::new(18., r.h - 58., r.w - 36., 22.)
}
pub fn prev(r: Rect) -> Rect {
    Rect::new(18., r.h - 32., 38., 22.)
}
pub fn next(r: Rect) -> Rect {
    Rect::new(62., r.h - 32., 38., 22.)
}
pub fn send(r: Rect) -> Rect {
    Rect::new(r.w - 110., r.h - 32., 92., 22.)
}
pub fn hit(v: &View, r: Rect, x: f64, y: f64) -> i32 {
    if close(r).contains(x, y) {
        return COLLAPSE;
    }
    if v.sending {
        return 0;
    }
    if let Some(q) = v.question() {
        for i in 0..q.labels.len() {
            if option(r, i).contains(x, y) {
                return OPTION + i as i32;
            }
        }
        if q.custom && custom(r).contains(x, y) {
            return CUSTOM;
        }
        if v.page > 0 && prev(r).contains(x, y) {
            return PREV;
        }
        if v.prompt
            .as_ref()
            .is_some_and(|p| v.page + 1 < p.questions.len())
            && next(r).contains(x, y)
        {
            return NEXT;
        }
        if v.can_send() && send(r).contains(x, y) {
            return SEND;
        }
    } else if v.quota_pages() > 1 {
        if v.quota_page() > 0 && prev(r).contains(x, y) { return QUOTA_PREV; }
        if v.quota_page() + 1 < v.quota_pages() && next(r).contains(x, y) { return QUOTA_NEXT; }
    }
    0
}

#[derive(Default)]
pub struct Monitor {
    pub view: View,
    process_rx: Option<mpsc::Receiver<Option<Activity>>>,
    process_cancel: Option<Arc<AtomicBool>>,
    last: Option<Instant>,
    active: Activity,
    activity_known: bool,
    pub bridge: crate::agent_desktop::Bridge,
}
impl Drop for Monitor {
    fn drop(&mut self) {
        if let Some(cancel) = self.process_cancel.take() {
            cancel.store(true, Ordering::Release);
        }
    }
}
impl Monitor {
    pub fn activity(&self) -> Option<Activity> {
        self.activity_known.then_some(self.active)
    }

    pub fn poll(&mut self, settings: crate::ai_quota::Settings, readings: &[Reading], profiles: &[Profile]) -> (bool, bool, bool) {
        if let Some(rx) = self.process_rx.as_ref() {
            match rx.try_recv() {
                Ok(activity) => {
                    self.active = activity.unwrap_or([false; AGENT_COUNT]);
                    self.activity_known = activity.is_some();
                    self.process_rx = None;
                    self.process_cancel = None;
                }
                Err(mpsc::TryRecvError::Disconnected) => {
                    self.active.fill(false);
                    self.activity_known = false;
                    self.process_rx = None;
                    self.process_cancel = None;
                }
                Err(mpsc::TryRecvError::Empty) => {}
            }
        }
        if self.process_rx.is_none()
            && self
                .last
                .is_none_or(|t| t.elapsed() >= Duration::from_millis(250))
        {
            self.last = Some(Instant::now());
            let (tx, rx) = mpsc::channel();
            let cancel = Arc::new(AtomicBool::new(false));
            let worker_cancel = cancel.clone();
            if std::thread::Builder::new()
                .name("agent-processes".into())
                .spawn(move || {
                    let _ = tx.send(processes(&worker_cancel));
                })
                .is_ok()
            {
                self.process_rx = Some(rx);
                self.process_cancel = Some(cancel);
            }
        }
        let (prompt, feedback) = self.bridge.poll(settings.codex_questions && self.active[Agent::Codex.index()]);
        let tiles = quota_tiles(self.active, profiles, readings, crate::ai_quota::now(), settings);
        let (changed, appeared) = self.view.replace_tiles(tiles);
        let question_changed = self.view.set_prompt(prompt);
        if let Some(feedback) = feedback {
            self.view.feedback = feedback;
        }
        (
            changed || question_changed || feedback.is_some(),
            appeared,
            question_changed && self.view.prompt.is_some(),
        )
    }
}

fn quota_tiles(active: Activity, profiles: &[Profile], readings: &[Reading], at: i64, settings: crate::ai_quota::Settings) -> Vec<Tile> {
    // A trigger controls when to read/show that one relay; it never makes the
    // relay a Codex/Claude quota or requires readings from either provider.
    let sources = profiles.iter()
        .filter(|row| row.supports_agent() && row.island_agent().is_some_and(|a| active[a.index()]))
        .map(|row| Tile::source(row, readings.iter().find(|r| r.matches_profile(row)), at));
    let local = [(Agent::Codex, settings.codex), (Agent::Claude, settings.claude),
                 (Agent::Antigravity, settings.antigravity)]
        .into_iter()
        .filter(|(agent, on)| *on && active[agent.index()])
        .map(|(agent, _)| Tile::new(agent, readings.iter().find(|r| r.provider == agent.provider()), at));
    sources.chain(local).collect()
}

fn processes(cancel: &AtomicBool) -> Option<Activity> {
    use windows::Win32::{
        Foundation::{CloseHandle, HWND, LPARAM},
        System::{
            Diagnostics::ToolHelp::*,
            RemoteDesktop::ProcessIdToSessionId,
            Threading::{GetCurrentProcessId, OpenProcess, PROCESS_QUERY_LIMITED_INFORMATION},
        },
        UI::WindowsAndMessaging::{EnumWindows, GetAncestor, GetWindowTextLengthW, GetWindowThreadProcessId, IsWindowVisible, GA_ROOTOWNER},
    };
    struct WindowPids {
        visible: HashSet<u32>,
        titled: HashSet<u32>,
    }
    unsafe extern "system" fn collect_windows(hwnd: HWND, param: LPARAM) -> windows::core::BOOL {
        if unsafe { GetAncestor(hwnd, GA_ROOTOWNER) == hwnd && GetWindowTextLengthW(hwnd) > 0 } {
            let mut pid = 0;
            unsafe { GetWindowThreadProcessId(hwnd, Some(&mut pid)); }
            if pid != 0 {
                unsafe {
                    let windows = &mut *(param.0 as *mut WindowPids);
                    windows.titled.insert(pid);
                    if IsWindowVisible(hwnd).as_bool() { windows.visible.insert(pid); }
                }
            }
        }
        true.into()
    }
    unsafe fn codex_desktop(pid: u32) -> bool {
        let Ok(process) = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid) else {
            return false;
        };
        let verified = crate::agent_desktop::verified_package(process);
        let _ = CloseHandle(process);
        verified
    }
    if cancel.load(Ordering::Acquire) { return None; }
    let mut result = [false; AGENT_COUNT];
    unsafe {
        let mut windows = WindowPids { visible: HashSet::new(), titled: HashSet::new() };
        EnumWindows(Some(collect_windows), LPARAM(&mut windows as *mut _ as isize)).ok()?;
        let mut own = 0;
        ProcessIdToSessionId(GetCurrentProcessId(), &mut own).ok()?;
        let snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0).ok()?;
        let mut p = PROCESSENTRY32W {
            dwSize: std::mem::size_of::<PROCESSENTRY32W>() as u32,
            ..Default::default()
        };
        if Process32FirstW(snapshot, &mut p).is_err() {
            let _ = CloseHandle(snapshot);
            return None;
        }
        {
            while !cancel.load(Ordering::Acquire) {
                // Process names alone match CLI, updater and tray hosts that survive a closed
                // desktop window. Hidden windows count only for the verified Codex desktop
                // package, which keeps its main window hidden while running in the tray.
                if !windows.titled.contains(&p.th32ProcessID) {
                    if Process32NextW(snapshot, &mut p).is_err() { break; }
                    continue;
                }
                let n = p
                    .szExeFile
                    .iter()
                    .position(|c| *c == 0)
                    .unwrap_or(p.szExeFile.len());
                let name = String::from_utf16_lossy(&p.szExeFile[..n]);
                let visible = windows.visible.contains(&p.th32ProcessID);
                let agent = if let Some(agent) = Agent::process(&name) {
                    (visible || (agent == Agent::Codex && codex_desktop(p.th32ProcessID)))
                        .then_some(agent)
                } else if name.eq_ignore_ascii_case("ChatGPT.exe") && codex_desktop(p.th32ProcessID) {
                    Some(Agent::Codex)
                } else {
                    None
                };
                if let Some(agent) = agent {
                    let mut process_session = 0;
                    if ProcessIdToSessionId(p.th32ProcessID, &mut process_session).is_ok() && process_session == own {
                        result[agent.index()] = true;
                    }
                }
                if Process32NextW(snapshot, &mut p).is_err() {
                    break;
                }
            }
        }
        let _ = CloseHandle(snapshot);
    }
    Some(result)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn agent_grid_fits_visible_tiles_without_clipping_and_does_not_match_web_hosts() {
        let v = View { tiles: Agent::ALL.into_iter().take(6).map(|a| Tile::new(a, None, 100)).collect(), ..Default::default() };
        let r = Rect::new(0., 0., crate::layout::A1_PANEL_WIDTH, crate::layout::A1_PANEL_HEIGHT);
        for i in 0..v.visible_tiles().len() {
            let a = tile_rect(r,i,v.visible_tiles().len());
            assert!(a.x >= 16. && a.x+a.w <= r.w-16. && a.y+a.h <= r.h-20.);
            for j in 0..i {
                let b = tile_rect(r,j,v.visible_tiles().len());
                assert!(b.x+b.w+8. <= a.x || a.x+a.w+8. <= b.x || b.y+b.h+8. <= a.y);
            }
        }
        assert!(v.compact_width() <= MAX_COMPACT_WIDTH);
        assert_eq!(Agent::process("DeepSeek Harness.exe"), Some(Agent::Harness));
        assert_eq!(Agent::process("Cursor.exe"), Some(Agent::Cursor));
        assert_eq!(Agent::process("node.exe"), None);
        assert_eq!(Agent::process("Antigravity.exe"), Some(Agent::Antigravity));
        assert_eq!(Agent::process("Antigravity-IDE.exe"), Some(Agent::Antigravity));
        assert_eq!(Agent::process("agy.exe"), None);
        assert_eq!(v.quota_pages(), 3);
    }
    #[test]
    fn all_prompt_choices_fit_above_custom_input_in_the_standard_shell() {
        let card = Rect::new(0., 0., crate::layout::A1_PANEL_WIDTH, crate::layout::A1_PANEL_HEIGHT);
        let mut view = View::default();
        view.set_prompt(Some(Prompt { token: 0, questions: vec![Question {
            id: "question".into(), text: "Choose an option".into(),
            labels: (1..=OPTIONS).map(|i| format!("Option {i}")).collect(), custom: true, multi: true,
        }] }));
        let input = custom(card);
        for i in 0..OPTIONS {
            let bounds = option(card, i);
            assert!(bounds.y + bounds.h < input.y);
            assert_eq!(hit(&view, card, bounds.x + 4., bounds.y + 4.), OPTION + i as i32);
        }
        assert!(input.y + input.h < send(card).y);
        assert_eq!(hit(&view, card, input.x + 4., input.y + 4.), CUSTOM);
    }
    fn relay(id: usize, agent: Option<Agent>) -> Profile {
        Profile { id: format!("{id:032x}"), provider: "sub2api".into(),
            site: "https://relay.example".into(), name: format!("Relay {id}"), agent }
    }
    #[test]
    fn only_the_bound_running_agent_surfaces_a_relay_without_builtin_readings() {
        let profiles = [relay(1, None), relay(2, Some(Agent::Cursor)), relay(3, Some(Agent::Claude))];
        assert!(quota_tiles([false; AGENT_COUNT], &profiles, &[], 100, Default::default()).is_empty());
        let mut activity = [false; AGENT_COUNT];
        activity[Agent::Cursor.index()] = true;
        let tiles = quota_tiles(activity, &profiles, &[], 100, Default::default());
        assert_eq!(tiles.iter().map(Tile::title).collect::<Vec<_>>(), ["Relay 2"]);
        assert!(tiles[0].is_relay());
        assert_eq!(tiles[0].relay_trigger(), Some(Agent::Cursor));
        assert_eq!(tiles[0].wallet, ["等待余额检测"]);
        assert_eq!(tiles[0].agent(), None, "relay does not enable Cursor local quota");
        let mut view = View::default();
        assert_eq!(view.replace_tiles(tiles.clone()), (true, true));
        assert_eq!(view.replace_tiles(tiles), (false, false));
        assert_eq!(view.replace_tiles(quota_tiles([false; AGENT_COUNT], &profiles, &[], 101, Default::default())), (true, false));
        assert!(view.visible_tiles().is_empty());
    }
    #[test]
    fn antigravity_tile_follows_its_own_process_without_other_agents() {
        let mut active = Activity::default();
        active[Agent::Antigravity.index()] = true;
        assert!(quota_tiles(active, &[], &[], 100, Default::default()).is_empty());
        let tiles = quota_tiles(active, &[], &[], 100, crate::ai_quota::Settings { antigravity: true, ..Default::default() });
        assert_eq!(tiles.len(), 1);
        assert_eq!(tiles[0].agent(), Some(Agent::Antigravity));
        assert_eq!(tiles[0].antigravity.unwrap().count(), 0);
        let mut view = View::default();
        assert_eq!(view.replace_tiles(tiles), (true, true));
        assert_eq!(view.replace_tiles(quota_tiles(Activity::default(), &[], &[], 101, Default::default())), (true, false));
    }
    #[test]
    fn relay_still_appears_when_its_codex_holder_is_running_with_local_quota_off() {
        let mut active = Activity::default();
        active[Agent::Codex.index()] = true;
        active[Agent::Claude.index()] = true;
        let profiles = [relay(1, Some(Agent::Codex)), relay(2, None)];
        let defaults = crate::ai_quota::Settings::default();
        let tiles = quota_tiles(active, &profiles, &[], 100, defaults);
        assert_eq!(tiles.iter().map(Tile::title).collect::<Vec<_>>(), ["Relay 1"]);
        assert_eq!(tiles[0].relay_trigger(), Some(Agent::Codex));
        active[Agent::Codex.index()] = false;
        assert!(quota_tiles(active, &profiles, &[], 100, defaults).is_empty());
        let opt_in = crate::ai_quota::Settings { claude: true, ..defaults };
        assert_eq!(quota_tiles(active, &profiles, &[], 100, opt_in)[0].agent(), Some(Agent::Claude));
    }
    #[test]
    fn profile_quota_only_appears_with_its_own_desktop_or_selected_agent() {
        let mut active = Activity::default();
        active[Agent::OpenCode.index()] = true;
        let source = |id, provider: &str, agent| Profile { id: format!("{id:032x}"), provider: provider.into(), site: String::new(), name: provider.into(), agent };
        let profiles = [source(1,"opencode",None), source(2,"deepseek",None), source(3,"doubao",Some(Agent::OpenCode)), source(4,"cursor",None)];
        let tiles = quota_tiles(active, &profiles, &[], 100, Default::default());
        assert_eq!(tiles.iter().map(Tile::title).collect::<Vec<_>>(), ["doubao"]);
        assert!(tiles.iter().all(|t| t.is_source() && !t.is_relay()));
    }
    #[test]
    fn disabled_agents_never_open_an_empty_tile_and_cross_binding_uses_only_the_selected_process() {
        let active = [true; AGENT_COUNT];
        let defaults = crate::ai_quota::Settings::default();
        assert!(quota_tiles(active, &[], &[], 100, defaults).is_empty());
        let mut source = relay(1, None);
        source.provider = "zcode".into();
        assert!(quota_tiles(active, &[source.clone()], &[], 100, defaults).is_empty());
        source.agent = Some(Agent::Harness);
        let mut active = Activity::default();
        active[Agent::ZCode.index()] = true;
        assert!(quota_tiles(active, &[source.clone()], &[], 100, defaults).is_empty());
        active[Agent::Harness.index()] = true;
        assert_eq!(quota_tiles(active, &[source], &[], 100, defaults).len(), 1);
    }
    #[test]
    fn quota_pages_are_bounded_and_reachable_when_many_relays_share_a_trigger() {
        let profiles = (0..12).map(|i| relay(i, Some(Agent::ZCode))).collect::<Vec<_>>();
        let mut active = [false; AGENT_COUNT];
        active[Agent::ZCode.index()] = true;
        let mut view = View::default();
        view.replace_tiles(quota_tiles(active, &profiles, &[], 100, Default::default()));
        assert_eq!(view.quota_pages(), 6);
        assert_eq!(view.visible_tiles().len(), 2);
        let card = Rect::new(0., 0., crate::layout::A1_PANEL_WIDTH, crate::layout::A1_PANEL_HEIGHT);
        let control = next(card);
        let last = tile_rect(card, 1, 2);
        assert!(last.y + last.h < control.y);
        assert_eq!(hit(&view, card, control.x + 2., control.y + 2.), QUOTA_NEXT);
        for _ in 1..view.quota_pages() { view.move_quota_page(1); }
        assert_eq!(view.visible_tiles().len(), 2);
        assert_eq!(view.visible_tiles().last().unwrap().relay_trigger(), Some(Agent::ZCode));
        view.replace_tiles(Vec::new());
        assert_eq!(view.quota_page(), 0);
    }
    #[test]
    fn zcode_only_falls_back_to_tokens_without_either_window() {
        let mut tile = Tile::new(Agent::ZCode, None, 100);
        assert_eq!(tile.fallback_tokens(), None);

        let token = crate::ai_quota::TokenQuota { remaining: 0, total: 1_000_000 };
        tile.token_quota = Some(token);
        assert_eq!(tile.fallback_tokens(), Some(token));
        assert_eq!(tile.fallback_tokens().unwrap().compact_label(), "0 TOKEN");

        for (hour, week) in [(Some(0.), None), (None, Some(0.)), (Some(20.), Some(10.))] {
            tile.hour = hour;
            tile.week = week;
            assert_eq!(tile.fallback_tokens(), None);
        }
    }
    #[test]
    fn requires_each_answer_and_sends_only_once() {
        let mut v = View::default();
        let q = |id: &str| Question {
            id: id.into(),
            text: "选择".into(),
            labels: vec!["是".into()],
            custom: true,
            multi: false,
        };
        v.set_prompt(Some(Prompt {
            token: 5,
            questions: vec![q("a"), q("b")],
        }));
        v.choose(0);
        assert!(v.submission().is_none());
        v.page = 1;
        assert!(v.start_edit());
        v.draft = "自定义".encode_utf16().collect();
        v.finish_edit(true);
        let sent = v.submission().unwrap();
        assert_eq!(sent.token, 5);
        assert_eq!(sent.answers["b"], vec!["自定义"]);
        assert!(v.submission().is_none());
    }
}
