use serde_json::Value;
use std::time::{Duration, Instant};

pub fn translation(snapshot: &Value, enabled: bool) -> &str {
    let frame = &snapshot["frame"];
    let original = frame["currentLine"].as_str().unwrap_or("").trim();
    frame["currentTranslation"].as_str().map(str::trim)
        .filter(|line| enabled && !line.is_empty() && *line != original)
        .unwrap_or("")
}

pub struct TranslationMotion {
    current: String,
    previous: String,
    started: Instant,
    from_presence: f64,
    from_alpha: f64,
}

impl Default for TranslationMotion {
    fn default() -> Self {
        Self { current: String::new(), previous: String::new(), started: Instant::now(), from_presence: 0., from_alpha: 0. }
    }
}

#[derive(Clone, Copy)]
pub struct TranslationFrame<'a> {
    pub previous: &'a str,
    pub presence: f64,
    pub mix: f64,
    pub outgoing: f64,
}

impl TranslationMotion {
    const DURATION: Duration = Duration::from_millis(180);

    pub fn update(&mut self, text: &str, now: Instant) -> bool {
        if text == self.current { return false; }
        let frame = self.sample(&self.current, now, true);
        let had_text = !self.current.is_empty();
        let (presence, outgoing) = (frame.presence, if had_text { frame.mix } else { frame.outgoing });
        self.from_presence = presence;
        self.from_alpha = outgoing;
        if had_text {
            self.previous = std::mem::take(&mut self.current);
        }
        self.current = text.into();
        self.started = now;
        true
    }

    pub fn moving(&self) -> bool {
        self.started.elapsed() < Self::DURATION
    }

    pub fn sample<'a>(&'a self, text: &str, now: Instant, animate: bool) -> TranslationFrame<'a> {
        let present = if text.is_empty() { 0. } else { 1. };
        if !animate || self.current != text {
            return TranslationFrame { previous: "", presence: present, mix: 1., outgoing: 0. };
        }
        let t = (now.saturating_duration_since(self.started).as_secs_f64() / Self::DURATION.as_secs_f64()).min(1.);
        let mix = t * t * (3. - 2. * t);
        TranslationFrame { previous: &self.previous, presence: self.from_presence + (present - self.from_presence) * mix,
            mix, outgoing: self.from_alpha * (1. - mix) }
    }
}

#[derive(Default)]
pub struct Fill {
    transition: Option<(Instant, Duration, f64, f64)>,
}

pub fn progress(snapshot: &Value) -> f64 {
    let frame = &snapshot["frame"];
    frame["wordScanProgress"].as_f64().or_else(|| frame["lineProgress"].as_f64()).unwrap_or(0.).clamp(0., 1.)
}

impl Fill {
    pub fn observe(&mut self, old: &Value, new: &Value, sampled: Instant, interval: Duration) {
        let from = self.sample(old, sampled);
        let target = progress(new);
        let advance = new["positionSeconds"].as_f64().unwrap_or_default()
            - old["positionSeconds"].as_f64().unwrap_or_default();
        let same_line = old["track"]["id"] == new["track"]["id"]
            && old["track"]["sourceApp"] == new["track"]["sourceApp"]
            && old["sourceId"] == new["sourceId"]
            && old["frame"]["currentLineIndex"] == new["frame"]["currentLineIndex"]
            && old["frame"]["currentLine"] == new["frame"]["currentLine"]
            && old["frame"]["wordScanProgress"].is_number() == new["frame"]["wordScanProgress"].is_number();
        let continuous = old["isPlaying"] == true && new["isPlaying"] == true && same_line
            && advance > 0. && advance <= (interval.as_secs_f64() * 3.).clamp(0.25, 0.5)
            && target > from && target >= progress(old);
        self.transition = continuous.then_some((sampled, interval.min(Duration::from_millis(90)), from, target));
    }

    pub fn sample(&self, snapshot: &Value, now: Instant) -> f64 {
        let Some((start, duration, from, target)) = self.transition else { return progress(snapshot); };
        if duration.is_zero() { return target; }
        let t = (now.saturating_duration_since(start).as_secs_f64() / duration.as_secs_f64()).min(1.);
        from + (target - from) * t
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn translation_rows_use_only_the_current_translation() {
        let frame = |line: &str| json!({"frame":{"currentLine":"原文","nextLine":"下一句","currentTranslation":line}});
        assert_eq!(translation(&frame("   "), true), "");
        assert_eq!(translation(&frame("原文"), true), "");
        assert_eq!(translation(&frame("  Translated  "), true), "Translated");
        assert_eq!(translation(&frame("Translated"), false), "");
    }

    #[test]
    fn translation_can_reverse_halfway_and_finishes_with_no_reserved_row() {
        let now = Instant::now();
        let half = TranslationMotion::DURATION / 2;
        let mut motion = TranslationMotion::default();
        assert!(motion.update("Translated", now));
        assert_eq!(motion.sample("Translated", now + half, true).presence, 0.5);
        assert!(motion.update("", now + half));
        let fading = motion.sample("", now + half, true);
        assert_eq!(fading.presence, 0.5);
        assert_eq!(fading.previous, "Translated");
        assert_eq!(motion.sample("", now + half * 3, true).presence, 0.);
        assert_eq!(motion.sample("", now + half, false).presence, 0.);
    }

    #[test]
    fn fill_interpolates_measured_samples_and_never_predicts_through_pause_or_seek() {
        let clock = Instant::now();
        let interval = Duration::from_millis(90);
        let snapshot = |position, fraction, playing| json!({"track":{"id":"known"}, "positionSeconds":position,
            "isPlaying": playing, "frame":{"currentLineIndex":4,"wordScanProgress":fraction}});
        let a = snapshot(4., 0.2, true);
        let b = snapshot(4.09, 0.4, true);
        let mut fill = Fill::default();
        fill.observe(&a, &b, clock, interval);
        assert!((fill.sample(&b, clock + interval / 2) - 0.3).abs() < 1e-10);
        assert_eq!(fill.sample(&b, clock + interval * 3), 0.4);
        let paused = snapshot(4.09, 0.4, false);
        fill.observe(&b, &paused, clock + interval, interval);
        assert_eq!(fill.sample(&paused, clock + interval * 3), 0.4);
        let seek = snapshot(4.01, 0.1, true);
        fill.observe(&b, &seek, clock + interval, interval);
        assert_eq!(fill.sample(&seek, clock + interval), 0.1);
    }
}
