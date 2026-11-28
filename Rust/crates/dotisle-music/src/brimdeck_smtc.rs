//! Native Rust adaptation of BrimDeck MediaRouting.cs and MediaSwapGuard.cs
//! at d3215210e2f337c93784e862bea9830754030819 (Apache-2.0).
//! See licenses/BrimDeck-NOTICE.txt. The swap guard is applied only to browsers.

use std::{collections::HashSet, time::{Duration, Instant}};

pub(crate) fn artist_album(source: &str, artist: String, album: String) -> (String, String) {
    if source == "AppleMusic" && album.is_empty() {
        if let Some((artist, album)) = artist.split_once(" — ").filter(|(artist, _)| !artist.is_empty()) {
            return (artist.to_owned(), album.to_owned());
        }
    }
    (artist, album)
}

fn same_song(first: (&str, &str), second: (&str, &str)) -> bool {
    if first.0.trim().to_lowercase() != second.0.trim().to_lowercase() { return false; }
    if first.1.trim().is_empty() || second.1.trim().is_empty() { return true; }
    const SEPARATORS: [char; 9] = ['/', ',', '、', '&', ';', '／', '，', '＆', '；'];
    let joined = |s: &str| s.chars().filter(|c| !c.is_whitespace() && !SEPARATORS.contains(c)).collect::<String>().to_lowercase();
    if joined(first.1) == joined(second.1) { return true; }
    let names = |s: &str| s.split(SEPARATORS).map(joined).filter(|s| !s.is_empty()).collect::<HashSet<_>>();
    let a = names(first.1);
    let b = names(second.1);
    !a.is_empty() && !b.is_empty() && (a.is_subset(&b) || b.is_subset(&a))
}

#[derive(Default)]
pub(crate) struct BrowserSwapGuard(Option<Instant>);

impl BrowserSwapGuard {
    pub(crate) fn holds(&mut self, shown_playing: bool, shown: (&str, &str), read_playing: bool, read: (&str, &str), position: Option<f64>, now: Instant) -> bool {
        let fresh = read_playing && position.is_none_or(|p| p <= 3.);
        if !shown_playing || shown.0.trim().is_empty() || !read.0.trim().is_empty() && (same_song(shown, read) || fresh) {
            self.0 = None;
            return false;
        }
        let since = *self.0.get_or_insert(now);
        if now.saturating_duration_since(since) < Duration::from_millis(1500) { return true; }
        self.0 = None;
        false
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_missing_apple_album_is_recovered_from_artist_field() {
        assert_eq!(artist_album("AppleMusic", "Artist — Album — Deluxe".into(), "".into()), ("Artist".into(), "Album — Deluxe".into()));
        for (source, album) in [("Spotify", ""), ("AppleMusic", "Known")] {
            assert_eq!(artist_album(source, "Artist — Album".into(), album.into()), ("Artist — Album".into(), album.into()));
        }
    }

    #[test]
    fn browser_ignores_transient_tab_but_accepts_persistent_change_or_fresh_song() {
        let now = Instant::now();
        let mut g = BrowserSwapGuard::default();
        let song = ("Song", "A / B");
        let tab = ("Other tab", "");
        assert!(g.holds(true, song, false, tab, Some(41.), now));
        assert!(g.holds(true, song, true, tab, Some(41.), now + Duration::from_secs(1)));
        assert!(!g.holds(true, song, false, tab, Some(41.), now + Duration::from_millis(1500)));
        assert!(!g.holds(true, song, true, ("Next track", "C"), Some(0.5), now));
        assert!(!g.holds(true, song, false, ("Song", "A"), Some(41.), now));
        assert!(g.holds(true, song, true, ("Song", "C"), Some(41.), now));
    }
}

const TICKS_PER_SECOND: i64 = 10_000_000;
const MAX_TIMELINE: i64 = 86_400 * TICKS_PER_SECOND;

/// WinRT positions are absolute within the reported interval, not song-relative.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) struct TimelineReading {
    pub(crate) start: i64,
    pub(crate) end: i64,
    pub(crate) min_seek: Option<i64>,
    pub(crate) max_seek: Option<i64>,
    pub(crate) position: i64,
    pub(crate) stamp_ms: i64,
}

impl TimelineReading {
    fn end(self) -> Option<i64> {
        let end = if self.end > self.start { self.end } else { self.max_seek? };
        let duration = end.checked_sub(self.start)?;
        (self.start >= 0 && (1..=MAX_TIMELINE).contains(&duration)).then_some(end)
    }

    pub(crate) fn duration(self) -> f64 {
        self.end().map_or(0., |end| (end - self.start) as f64 / TICKS_PER_SECOND as f64)
    }

    pub(crate) fn position(self, now_ms: i64) -> Option<i64> {
        let end = self.end()?;
        (self.stamp_ms > 0 && self.stamp_ms <= now_ms.saturating_add(5000)
            && (self.start..=end).contains(&self.position)).then(|| self.position - self.start)
    }

    pub(crate) fn seek(self, seconds: f64) -> Option<i64> {
        let end = self.end()?;
        if !seconds.is_finite() || !(0.0..=86_400.0).contains(&seconds) { return None; }
        let min = self.min_seek.unwrap_or(self.start).clamp(self.start, end);
        let max = self.max_seek.filter(|&v| v > self.start).unwrap_or(end).clamp(self.start, end);
        (min < max).then(|| self.start.saturating_add((seconds * TICKS_PER_SECOND as f64).round() as i64).clamp(min, max))
    }
}

pub(crate) fn ticks_to_seconds(ticks: i64) -> f64 { ticks as f64 / TICKS_PER_SECOND as f64 }

/// Live app-title and timeline updates arrive separately. An unchanged timeline
/// on the first sample of a new song still belongs to the old song.
#[derive(Default)]
pub(crate) struct TimelineOwnership {
    key: String,
    last: Option<TimelineReading>,
    blocked: Option<TimelineReading>,
}

impl TimelineOwnership {
    pub(crate) fn accept(&mut self, key: &str, read: TimelineReading) -> bool {
        if self.key != key {
            self.key = key.to_owned();
            // Zero is already safe for the new song, even when its first update
            // happens to be identical; never carry a nonzero cursor across.
            self.blocked = self.last.filter(|old| old.position > old.start && same_reading(*old, read));
        }
        self.last = Some(read);
        if self.blocked.is_some_and(|old| same_reading(old, read)) { return false; }
        self.blocked = None;
        true
    }
}

fn same_reading(a: TimelineReading, b: TimelineReading) -> bool {
    (a.start, a.end, a.position, a.stamp_ms) == (b.start, b.end, b.position, b.stamp_ms)
}

/// The Apple Music SMTC publisher reports integer seconds. Intersect the
/// possible start times and use their midpoint rather than following rounding.
/// Adapted from BrimDeck MediaRouting.FromWholeSeconds (Apache-2.0).
#[derive(Default)]
pub(crate) struct WholeSecondClock(Option<(f64, f64)>);

impl WholeSecondClock {
    pub(crate) fn correct(&mut self, reading: TimelineReading, position: i64, playing: bool, rate: f64) -> f64 {
        let raw = ticks_to_seconds(position);
        if !playing || rate != 1. || position % TICKS_PER_SECOND != 0 {
            self.0 = None;
            return raw;
        }
        let latest = reading.stamp_ms as f64 / 1000. - raw;
        let earliest = latest - 1.;
        let (a, b) = self.0.filter(|(a,b)| *a < latest && earliest < *b)
            .map_or((earliest,latest), |(a,b)| (a.max(earliest), b.min(latest)));
        self.0 = Some((a,b));
        (latest + raw - (a + b) * 0.5).clamp(0., reading.duration())
    }
}

#[cfg(test)]
mod timeline_tests {
    use super::*;
    fn read(position: i64, stamp_ms: i64) -> TimelineReading {
        TimelineReading { start: 30*TICKS_PER_SECOND, end: 130*TICKS_PER_SECOND, min_seek: Some(35*TICKS_PER_SECOND), max_seek: Some(125*TICKS_PER_SECOND), position: position*TICKS_PER_SECOND, stamp_ms }
    }
    #[test]
    fn normalizes_nonzero_origin_and_keeps_seek_in_absolute_window() {
        let r = read(50, 1000);
        assert_eq!(r.duration(), 100.);
        assert_eq!(r.position(1000), Some(20*TICKS_PER_SECOND));
        assert_eq!(r.seek(20.), Some(50*TICKS_PER_SECOND));
        assert_eq!(r.seek(0.), Some(35*TICKS_PER_SECOND));
        assert_eq!(r.seek(99.), Some(125*TICKS_PER_SECOND));
        assert_eq!(read(129, 9000).position(1000), None);
        assert_eq!(read(29, 1000).position(1000), None);
        assert_eq!(r.seek(f64::NAN), None);
    }
    #[test]
    fn previous_track_progress_cannot_be_reused_by_new_metadata() {
        let mut g=TimelineOwnership::default(); let old=read(70,1000);
        assert!(g.accept("A", old));
        assert!(!g.accept("B", old));
        assert!(!g.accept("B", old));
        assert!(g.accept("B", read(31,1100)));
    }
    #[test]
    fn apple_rounding_smooths_distinct_samples_but_does_not_guess_paused_position() {
        let mut clock=WholeSecondClock::default();
        let a=read(35,10000); let b=read(36,10600);
        assert_eq!(clock.correct(a,5*TICKS_PER_SECOND,true,1.),5.5);
        assert!((clock.correct(b,6*TICKS_PER_SECOND,true,1.)-6.3).abs()<0.0001);
        let seek=read(50,12000);
        assert_eq!(clock.correct(seek,20*TICKS_PER_SECOND,true,1.),20.5);
        assert_eq!(clock.correct(seek,20*TICKS_PER_SECOND,false,1.),20.);
    }
}
