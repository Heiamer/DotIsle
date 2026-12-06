//! Generic SMTC timeline adapted from H0308/taskbar-lyrics-displayer
//! src/media/smtc/sampled_timeline.h at 3fae9287dfb0 (Apache-2.0).
//! DotIsle uses a monotonic presentation clock and honors SMTC playback rate.

#[derive(Default)]
pub(crate) struct SampledTimeline {
    last: Option<(f64, i64)>,
    anchor: f64,
    seconds: f64,
    playing: bool,
    moving: bool,
    rate: f64,
    presented: Option<f64>,
}

impl SampledTimeline {
    fn estimate(&self, now: f64) -> f64 {
        self.seconds + if self.playing && self.moving { (now - self.anchor).max(0.) * self.rate } else { 0. }
    }

    pub(crate) fn observe(&mut self, sample: Option<(f64, i64)>, playing: bool, rate: f64, unix: i64, now: f64) {
        let rate = if (0.0..=32.).contains(&rate) { rate } else { 1. };
        let state_changed = playing != self.playing || rate != self.rate;
        if state_changed {
            self.seconds = self.estimate(now);
            self.anchor = now;
            self.playing = playing;
            self.rate = rate;
        }
        let Some((raw, timestamp)) = sample else { return };
        let timestamp = if timestamp > 0 && timestamp <= unix.saturating_add(5000) { timestamp } else { 0 };
        let position_changed = self.last.is_none_or(|(p, _)| raw != p);
        let older = self.last.is_some_and(|(_, t)| t > 0 && timestamp > 0 && timestamp < t);
        if older || self.last == Some((raw, timestamp)) { return }
        let first = self.last.is_none();
        let moved_back = self.last.is_some_and(|(previous, _)| raw < previous);
        self.last = Some((raw, timestamp));
        // When paused, a new timestamp alone must not drag the line backwards.
        if !playing && !position_changed { return }
        // A new timestamp with the same position during steady playback can
        // be a buffering update. Wait for motion instead of extending it.
        let stalled = playing && !position_changed && !state_changed;
        let age = if playing && !stalled && timestamp > 0 { unix.saturating_sub(timestamp).max(0) as f64 / 1000. } else { 0. };
        let incoming = raw + age * rate;
        if first || !playing || stalled || moved_back || (incoming - self.estimate(now)).abs() > 0.25 {
            self.presented = None;
        }
        self.seconds = incoming;
        self.anchor = now;
        self.moving = !stalled && timestamp > 0;
    }

    pub(crate) fn position(&mut self, now: f64, duration: f64) -> f64 {
        let mut value = self.estimate(now).max(self.presented.unwrap_or(0.));
        if duration > 0. { value = value.min(duration); }
        self.presented = Some(value);
        value
    }

    pub(crate) fn hold(&mut self, now: f64, duration: f64) {
        let seconds = self.position(now, duration);
        self.hold_at(seconds, now);
    }

    pub(crate) fn hold_at(&mut self, seconds: f64, now: f64) {
        self.seconds = seconds;
        self.anchor = now;
        self.moving = false;
        self.presented = None;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn attach_uses_existing_timestamp_and_pause_ignores_timestamp_only_updates() {
        let mut t = SampledTimeline::default();
        t.observe(Some((5., 1000)), true, 1., 4000, 0.);
        assert_eq!(t.position(0., 100.), 8.);
        t.observe(Some((5., 5000)), false, 1., 5000, 1.);
        assert_eq!(t.position(3., 100.), 9.);
        t.observe(Some((5., 8000)), true, 1., 8000, 4.);
        // A fresh playing sample is authoritative, unlike a timestamp-only paused update.
        assert_eq!(t.position(5., 100.), 6.);
    }

    #[test]
    fn out_of_order_samples_do_not_move_lyrics_and_paused_seek_to_zero_works() {
        let mut t = SampledTimeline::default();
        t.observe(Some((20., 2000)), true, 1., 2000, 0.);
        t.observe(Some((2., 1000)), true, 1., 3000, 1.);
        assert_eq!(t.position(1., 100.), 21.);
        t.observe(Some((0., 4000)), false, 1., 4000, 2.);
        assert_eq!(t.position(3., 100.), 0.);
    }

    #[test]
    fn small_correction_is_continuous_but_real_seek_and_rate_are_respected() {
        let mut t = SampledTimeline::default();
        t.observe(Some((10., 1000)), true, 2., 1000, 0.);
        assert_eq!(t.position(1., 100.), 12.);
        t.observe(Some((11.9, 2000)), true, 2., 2000, 1.);
        assert_eq!(t.position(1., 100.), 12.);
        t.observe(Some((2., 3000)), true, 2., 3000, 2.);
        assert_eq!(t.position(3., 100.), 4.);
    }

    #[test]
    fn changed_rate_does_not_reage_an_existing_sample() {
        let mut t = SampledTimeline::default();
        t.observe(Some((10., 1000)), true, 1., 1000, 0.);
        t.observe(Some((10., 1000)), true, 0.5, 11000, 10.);
        assert_eq!(t.position(10., 100.), 20.);
        assert_eq!(t.position(12., 100.), 21.);
        t.observe(Some((10., 1000)), true, 0., 13000, 12.);
        assert_eq!(t.position(30., 100.), 21.);
    }

    #[test]
    fn a_stalled_sample_holds_until_player_reports_new_progress() {
        let mut t = SampledTimeline::default();
        t.observe(Some((10., 1000)), true, 1., 1000, 0.);
        assert_eq!(t.position(1., 100.), 11.);
        t.observe(Some((10., 2000)), true, 1., 2100, 1.1);
        assert_eq!(t.position(8., 100.), 10.);
        t.observe(Some((55., 9000)), true, 1., 9000, 8.);
        assert_eq!(t.position(8., 100.), 55.);
        t.observe(Some((5., 10000)), true, 1., 10000, 9.);
        assert_eq!(t.position(9., 100.), 5.);
    }
}
