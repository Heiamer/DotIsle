//! State and honest capability boundaries for the island todo and music work surfaces.
//! Clipboard contents and todo snapshots never leave this process or survive the surface.
use crate::layout::Rect;
use std::time::{Duration, Instant};

pub const TODO_UNDO: i32 = 90;
pub const TODO_PASTE: i32 = 91;
pub const TODO_CREATE: i32 = 92;
pub const TODO_EDIT: i32 = 93;
pub const TODO_BACK: i32 = 94;
pub const TODO_RETRY: i32 = 1113;
pub const MUSIC_QUEUE_BACK: i32 = 96;
pub const MUSIC_QUEUE_OPEN: i32 = 97;
pub const TODO_SNOOZE_BASE: i32 = 1100;
pub const UNDO_LIFETIME: Duration = Duration::from_secs(5);

pub fn todo_can_snooze(todo: &crate::todos::Todo, now: &crate::todos::Now) -> bool {
    !todo.daily && !todo.done(now)
        && crate::todos::valid_date(&todo.date) && crate::todos::valid_time(&todo.time)
        && format!("{} {}", todo.date, todo.time) > format!("{} {}", now.date, now.time)
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum TodoAction { Complete, Snooze }

#[derive(Clone, Debug)]
pub struct TodoMutation {
    pub id: String,
    pub before: crate::todos::Todo,
    pub expected: crate::todos::Todo,
    pub original_index: usize,
    pub action: TodoAction,
    pub undo: Option<Instant>,
    pub error: Option<String>,
}
impl TodoMutation {
    /// A restore is allowed only for the exact object this mutation produced.
    /// In particular, a daily task is never restored with complete(id, false).
    pub fn may_undo(&self, current: &[crate::todos::Todo], now: Instant) -> bool {
        self.error.is_none()
            && self.undo.is_some_and(|until| now < until)
            && current.get(self.original_index) == Some(&self.expected)
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum TodoSurface {
    List,
    Create,
    Snooze { id: String, original_index: usize },
}
impl Default for TodoSurface { fn default() -> Self { Self::List } }

#[derive(Clone, Debug)]
pub struct TodoPreview {
    pub raw: String,
    pub draft: Option<crate::quick_reminder::Draft>,
    pub message: Option<String>,
    pub busy: bool,
    /// A bounded idempotency key and a unique preview token; neither contains clipboard text.
    pub request: Option<String>,
    pub token: Option<String>,
}
impl Default for TodoSurfaceState {
    fn default() -> Self { Self { surface: TodoSurface::List, preview: None, mutation: None, feedback: None, next_identity: 1 } }
}
#[derive(Clone, Debug)]
pub struct TodoSurfaceState {
    pub surface: TodoSurface,
    pub preview: Option<TodoPreview>,
    pub mutation: Option<TodoMutation>,
    pub feedback: Option<(String, Instant)>,
    next_identity: u64,
}
impl TodoSurfaceState {
    pub fn clear_transient(&mut self) {
        self.surface = TodoSurface::List;
        self.preview = None; // Explicitly discard clipboard text when leaving the work surface.
        self.feedback = None;
        if self.mutation.as_mut().is_some_and(|m| m.error.is_some()) { self.mutation = None; }
    }
    pub fn next_identity(&mut self) -> (String, String) {
        let next = self.next_identity;
        self.next_identity = self.next_identity.wrapping_add(1).max(1);
        (format!("island-request-{next}"), format!("island-preview-{next}"))
    }
    pub fn message(&self, now: Instant) -> Option<&str> {
        if let Some(error) = self.mutation.as_ref().and_then(|m| m.error.as_deref()) { return Some(error); }
        self.feedback.as_ref().filter(|(_, until)| *until > now).map(|(text, _)| text.as_str())
    }
    pub fn undo_expired(&mut self, now: Instant) -> bool {
        let expired = self.mutation.as_ref().is_some_and(|m| m.undo.is_some_and(|until| until <= now));
        if expired && self.mutation.as_ref().is_some_and(|m| m.error.is_none()) { self.mutation = None; }
        expired
    }
}

/// No provider currently exposes its in-app play queue through our media adapters.
///
/// `Unavailable` is the only honest state today: the media session carries the current
/// track and transport controls, never the app's own up-next list. `Ready` exists so the
/// card already knows how to render a real list, but nothing constructs it yet — a
/// queue row is only ever painted from `MusicQueueItem` values a real provider returned.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum MusicQueueStatus { Unavailable, Ready }

/// One real up-next entry. There is no constructor in production code yet: adding one
/// before a provider can fill it would only invite placeholder rows.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct MusicQueueItem {
    pub id: String,
    pub title: String,
    pub artist: String,
    /// True for the row that matches the playing track, so the list can mark it.
    pub current: bool,
}

#[derive(Clone, Debug)]
pub struct MusicQueue {
    pub status: MusicQueueStatus,
    /// Set only by a failed open/retry attempt; cleared whenever the card is entered.
    pub message: Option<String>,
    pub source_id: String,
    pub track_id: String,
    /// Empty unless a provider returned real rows.
    pub items: Vec<MusicQueueItem>,
    pub scroll: f64,
    pub scroll_target: f64,
}
impl Default for MusicQueue {
    fn default() -> Self {
        Self { status: MusicQueueStatus::Unavailable, message: None, source_id: String::new(), track_id: String::new(), items: Vec::new(), scroll: 0., scroll_target: 0. }
    }
}

#[derive(Clone, Debug, PartialEq)]
pub struct TodoPress {
    pub surface: TodoSurface,
    pub id: i32,
    pub task_id: Option<String>,
    pub row_y: f64,
}

#[derive(Clone, Debug, Default)]
pub struct PressBinding {
    pub todo: Option<TodoPress>,
}
impl PressBinding {
    pub fn todo(&mut self, surface: TodoSurface, id: i32, task_id: Option<String>, row_y: f64) {
        self.todo = Some(TodoPress { surface, id, task_id, row_y });
    }
    pub fn release_todo(&self, id: i32, surface: &TodoSurface) -> Option<String> {
        let press = self.todo.as_ref()?;
        (press.id == id && &press.surface == surface).then(|| press.task_id.clone()).flatten().or_else(|| (press.id == id && &press.surface == surface).then(String::new))
    }
}

/// The queue layer is its own 442 x 300 card, not a variant of the 476 x 192 music
/// card. It keeps the A1 header band (y=16, 19 DIP tall) and the same 18 DIP side
/// inset as every other A1 tool card, so the shell reads as the same family.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct QueueGeometry {
    pub width: f64,
    pub height: f64,
    pub back: Rect,
    /// Two complete rows or the empty state. The rest of the queue scrolls.
    pub viewport: Rect,
    /// The one primary action. Outside the stage so it never competes with rows.
    pub open: Rect,
    /// One line under the title, inside the stage's top inset.
    pub note: Rect,
}
pub const QUEUE_ROW_STEP: f64 = 46.;
pub const QUEUE_ROW_HEIGHT: f64 = 42.;
/// Breathing inset at the top and bottom of the stage, so no row touches the
/// stage's 11 DIP rounded corner.
pub const QUEUE_ROW_INSET: f64 = 6.;
pub fn music_queue_geometry() -> QueueGeometry {
    let width = lyric_core::island_layout::CARD_WIDTH;
    let height = lyric_core::island_layout::CARD_HEIGHT;
    QueueGeometry {
        width, height,
        back: Rect::new(width - 77., 16., 59., 28.),
        viewport: Rect::new(18., 56., width - 36., height - 108.),
        open: Rect::new((width - 158.) / 2., height - 44., 158., 28.),
        note: Rect::new(34., 68., width - 68., 20.),
    }
}
pub fn music_queue_row(index: usize, scroll: f64) -> Rect {
    let viewport = music_queue_geometry().viewport;
    let y = viewport.y + QUEUE_ROW_INSET + index as f64 * QUEUE_ROW_STEP - scroll;
    Rect::new(viewport.x, y, viewport.w, QUEUE_ROW_HEIGHT)
}
/// Full painted extent of `count` rows, including both insets. The last row does not
/// need a trailing step, so this is not `count * step`.
pub fn music_queue_content_height(count: usize) -> f64 {
    if count == 0 { 0. } else { (count - 1) as f64 * QUEUE_ROW_STEP + QUEUE_ROW_HEIGHT + QUEUE_ROW_INSET * 2. }
}
pub fn music_queue_max_scroll(count: usize) -> f64 {
    (music_queue_content_height(count) - music_queue_geometry().viewport.h).max(0.)
}
/// Rows fully inside the stage, so a half-clipped row is never painted or hit.
pub fn music_queue_visible_rows(scroll: f64) -> impl Iterator<Item = usize> {
    let g = music_queue_geometry();
    let top = g.viewport.y + QUEUE_ROW_INSET;
    let bottom = g.viewport.y + g.viewport.h;
    (0..64).filter(move |i| {
        let row = music_queue_row(*i, scroll);
        row.y >= top && row.y + row.h <= bottom
    })
}

/// Read text only after the explicit paste action. Retry transient clipboard contention,
/// close the clipboard on every exit path, and reject non-text/oversized data.
pub fn read_clipboard(hwnd: windows::Win32::Foundation::HWND) -> Result<String, String> {
    use std::ffi::c_void;
    #[link(name = "user32")]
    unsafe extern "system" {
        fn OpenClipboard(hwnd: *mut c_void) -> i32;
        fn CloseClipboard() -> i32;
        fn IsClipboardFormatAvailable(format: u32) -> i32;
        fn GetClipboardData(format: u32) -> *mut c_void;
    }
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn GlobalLock(memory: *mut c_void) -> *mut c_void;
        fn GlobalUnlock(memory: *mut c_void) -> i32;
        fn GlobalSize(memory: *mut c_void) -> usize;
    }
    unsafe {
        let mut opened = false;
        for attempt in 0..6u64 {
            if OpenClipboard(hwnd.0) != 0 { opened = true; break; }
            std::thread::sleep(Duration::from_millis(8 + attempt * 4));
        }
        if !opened { return Err("剪贴板正忙，请再点一次".into()); }
        let result = (|| {
            if IsClipboardFormatAvailable(13) == 0 { return Err("剪贴板中没有文本".into()); }
            let memory = GetClipboardData(13);
            if memory.is_null() { return Err("无法读取剪贴板文本".into()); }
            let size = GlobalSize(memory);
            if size < 2 || size > 8192 || size % 2 != 0 { return Err("剪贴板文本无效或过长".into()); }
            let ptr = GlobalLock(memory).cast::<u16>();
            if ptr.is_null() { return Err("无法读取剪贴板文本".into()); }
            let units = std::slice::from_raw_parts(ptr, size / 2);
            let end = units.iter().position(|unit| *unit == 0).unwrap_or(units.len());
            let text = String::from_utf16(&units[..end]).map_err(|_| "剪贴板不是有效的 Unicode 文本".to_owned());
            GlobalUnlock(memory);
            text
        })();
        CloseClipboard();
        let text = result?.replace("\r\n", "\n").replace('\r', "\n");
        if text.trim().is_empty() { return Err("剪贴板是空的，请先复制一句话".into()); }
        if text.chars().count() > 512 { return Err("输入最多 512 个字符，请缩短后重试".into()); }
        Ok(text)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::layout;
    fn overlap(a: Rect, b: Rect) -> bool { a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h }
    #[test]
    fn queue_layer_fits_two_complete_rows_and_can_scroll_to_the_end() {
        let g = music_queue_geometry();
        assert_eq!((g.width, g.height), (442., 213.));
        assert_eq!(g.viewport, Rect::new(18., 56., 406., 105.));
        // The header band is the A1 reference band: back button on the right, nothing else.
        assert_eq!(g.back, Rect::new(365., 16., 59., 28.));
        assert!(!overlap(g.back, g.open));
        assert!(!overlap(g.viewport, g.open));
        assert!(!overlap(g.viewport, g.back));
        assert!(g.note.x >= g.viewport.x && g.note.x + g.note.w <= g.viewport.x + g.viewport.w);
        // The primary action is the only thing below the stage, with an even margin.
        assert_eq!(g.open.y - (g.viewport.y + g.viewport.h), 8.);
        assert_eq!(g.height - (g.open.y + g.open.h), 16.);
        for i in 0..2 {
            let row = music_queue_row(i, 0.);
            assert_eq!(row, Rect::new(18., 62. + i as f64 * 46., 406., 42.));
            assert!(row.y >= g.viewport.y + 6. && row.y + row.h <= g.viewport.y + g.viewport.h);
        }
        assert_eq!(music_queue_visible_rows(0.).collect::<Vec<_>>(), vec![0, 1]);
        assert_eq!(music_queue_content_height(0), 0.);
        assert_eq!(music_queue_content_height(2), 100.);
        assert_eq!(music_queue_max_scroll(2), 0.);
        assert_eq!(music_queue_max_scroll(3), 41.);
        assert_eq!(music_queue_max_scroll(0), 0.);
        // A row is only ever painted whole: at the maximum scroll the last row is
        // complete and the first is either complete or gone, never half-drawn.
        for count in 1..=12 {
            let max = music_queue_max_scroll(count);
            for i in 0..count {
                let row = music_queue_row(i, max);
                let visible = row.y >= g.viewport.y + 6. && row.y + row.h <= g.viewport.y + g.viewport.h;
                let clipped = row.y < g.viewport.y + g.viewport.h && row.y + row.h > g.viewport.y + g.viewport.h;
                assert!(!clipped, "count {count} row {i} is half clipped at max scroll");
                if i == count - 1 { assert!(visible, "count {count} last row must be whole at max scroll"); }
            }
        }
    }
    #[test]
    fn queue_card_never_invents_rows() {
        // Nothing in production fills `items`, so the default card is the empty state.
        let queue = MusicQueue::default();
        assert_eq!(queue.status, MusicQueueStatus::Unavailable);
        assert!(queue.items.is_empty());
        assert!(queue.message.is_none());
        // A ready queue only ever carries rows a provider returned.
        let ready = MusicQueue { status: MusicQueueStatus::Ready, items: vec![MusicQueueItem { id: "a".into(), title: "曲".into(), artist: "人".into(), current: true }], ..Default::default() };
        assert_eq!(ready.items.len(), 1);
        assert!(ready.items[0].current);
    }
    #[test]
    fn whole_row_remains_complete_when_there_is_no_future_reminder() {
        for i in 0..3 {
            let row = layout::a1_todo_row_rect(442., i, 0.);
            assert!(layout::a1_todo_complete_hit(442., i, 0., false).contains(row.x + row.w - 3., row.y + 14.));
            let split = layout::a1_todo_complete_hit(442., i, 0., true);
            let time = layout::a1_todo_time_hit(442., i, 0.);
            assert_eq!(time.x - (split.x + split.w), 4.);
            assert!(!split.contains(time.x + 3., row.y + 14.));
        }
        let count = 7;
        for index in 0..count {
            let scroll = (index as f64 * layout::A1_TODO_ROW_STEP).min(layout::a1_todo_max_scroll(213., count));
            let point = 60.5 + index as f64 * layout::A1_TODO_ROW_STEP - scroll + 14.;
            assert_eq!(layout::a1_todo_hit(442., 213., count, scroll, 40., point), Some(index));
        }
        let first = layout::a1_todo_row_rect(442., 0, layout::A1_TODO_ROW_STEP);
        assert_eq!(first.y, 31.);
        assert_eq!(layout::a1_todo_hit(442., 213., count, layout::A1_TODO_ROW_STEP, 40., first.y + 14.), None);
    }
    #[test]
    fn preview_identity_is_bounded_unique_and_not_clipboard_text() {
        let mut state = TodoSurfaceState::default();
        let (request, token) = state.next_identity();
        let (next_request, next_token) = state.next_identity();
        assert!(request.len() <= 120 && token.len() <= 120);
        assert_ne!(request, next_request);
        assert_ne!(token, next_token);
        assert!(!token.contains("同一长度的中文剪贴板内容"));
        state.preview = Some(TodoPreview { raw: "不提交则丢弃".into(), draft: None, message: None, busy: false, request: Some(request), token: Some(token) });
        state.clear_transient();
        assert!(state.preview.is_none());
    }
    #[test]
    fn press_identity_is_not_a_list_index() {
        let mut binding = PressBinding::default();
        binding.todo(TodoSurface::List, 1000, Some("task-a".into()), 60.5);
        assert_eq!(binding.release_todo(1000, &TodoSurface::List).as_deref(), Some("task-a"));
        assert_eq!(binding.release_todo(1001, &TodoSurface::List), None);
        assert_eq!(binding.release_todo(1000, &TodoSurface::Create), None);
    }
    fn todo(id: &str, title: &str, completed: bool) -> crate::todos::Todo {
        crate::todos::Todo {
            id: id.into(), title: title.into(), content: String::new(),
            date: "2026-12-04".into(), time: "10:00".into(), daily: false,
            color: "#F3D79B".into(), completed,
            completed_date: completed.then(|| "2026-12-04".into()),
            last_reminded_date: None, snooze_until: None,
        }
    }
    fn snoozed(mut todo: crate::todos::Todo) -> crate::todos::Todo {
        todo.snooze_until = Some("2026-12-04 10:10".into());
        todo.last_reminded_date = Some("2026-12-04".into());
        todo
    }
    #[test]
    fn snooze_undo_indexes_the_full_list_not_the_visible_rows() {
        // One completed item sits above the target, so the panel drops it and the
        // visible row index (0) differs from the full `items` index (1).
        let mut items = vec![todo("done", "已完成", true), todo("target", "目标", false)];
        let before = items[1].clone();
        let expected = snoozed(before.clone());
        items[1] = expected.clone();
        let visible_index = items.iter().filter(|t| !t.completed).position(|t| t.id == "target").unwrap();
        let items_index = items.iter().position(|t| t.id == "target").unwrap();
        assert_eq!(visible_index, 0);
        assert_eq!(items_index, 1);
        assert_ne!(visible_index, items_index);
        let mutation = TodoMutation { id: "target".into(), before: before.clone(), expected: expected.clone(), original_index: items_index, action: TodoAction::Snooze, undo: Some(Instant::now() + UNDO_LIFETIME), error: None };
        assert!(mutation.may_undo(&items, Instant::now()));
        let stale = TodoMutation { original_index: visible_index, ..mutation.clone() };
        assert!(!stale.may_undo(&items, Instant::now()));
        items[items_index] = before.clone();
        assert_eq!(items[items_index], before);
        assert_eq!(items.iter().position(|t| t.id == "target"), Some(1));
    }
    #[test]
    fn snooze_undo_is_refused_after_an_external_reorder_or_delete() {
        let before = todo("target", "目标", false);
        let expected = snoozed(before.clone());
        let mutation = TodoMutation { id: "target".into(), before, expected: expected.clone(), original_index: 1, action: TodoAction::Snooze, undo: Some(Instant::now() + UNDO_LIFETIME), error: None };
        let reordered = vec![todo("done", "已完成", true), expected.clone(), todo("other", "别的", false)];
        assert!(mutation.may_undo(&reordered, Instant::now()));
        let deleted = vec![expected.clone(), todo("other", "别的", false)];
        assert!(!mutation.may_undo(&deleted, Instant::now()));
        let swapped = vec![expected.clone(), todo("done", "已完成", true)];
        assert!(!mutation.may_undo(&swapped, Instant::now()));
        let expired = TodoMutation { undo: Some(Instant::now()), ..mutation };
        assert!(!expired.may_undo(&reordered, Instant::now()));
    }
}
