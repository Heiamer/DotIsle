use crate::{lyrics_client::Timeline, sampled_smtc::SampledTimeline};
use lyric_core::models::Playback;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub(crate) enum TimingSource {
    #[default]
    Smtc,
    Netease,
    Qq,
}

#[derive(Default)]
pub struct PlaybackClock {
    identity: String,
    session: String,
    source: TimingSource,
    timeline: SampledTimeline,
    latest_timestamp: i64,
    source_floor: i64,
    duration: f64,
    playing: bool,
    manual_anchor: Option<(f64, f64)>,
    seek: Option<SeekReadback>,
    pub local: bool,
    pub status: String,
}

struct SeekReadback {
    target: f64,
    sent_ms: i64,
    until: f64,
    first: Option<(f64, i64)>,
}

impl PlaybackClock {
    pub(crate) fn begin_seek(&mut self, target: f64, sent_ms: i64, now: f64) {
        if self.identity.is_empty() { return; }
        self.timeline.hold(now, self.duration);
        self.manual_anchor = None;
        self.seek = Some(SeekReadback { target, sent_ms, until: now + 2.6, first: None });
    }

    pub(crate) fn observe(
        &mut self, p: &Playback, updated: i64, unix: i64, now: f64, rate: f64,
        source: TimingSource,
    ) -> f64 {
        let Some(track) = p.track.as_ref() else {
            *self = Self::default();
            self.status = "等待播放器".into();
            return 0.;
        };
        let identity = Timeline::build_stable_track_identity(track);
        if self.identity != identity || self.session != p.source_app_user_model_id {
            *self = Self::default();
            self.identity = identity;
            self.session.clone_from(&p.source_app_user_model_id);
        }
        if self.source != source {
            let held = self.position(now);
            self.timeline = SampledTimeline::default();
            self.timeline.hold_at(held, now);
            // A provider switch can expose an anchor from before the last
            // native sample. Do not age that older position back into use.
            self.source_floor = self.latest_timestamp;
            self.source = source;
        }
        self.duration = track.duration.as_secs_f64();
        let raw = p.raw_position.map(|raw| raw.as_secs_f64())
            .filter(|raw| *raw <= 86400. && (self.duration <= 0. || *raw <= self.duration + 5.));
        let sample = raw.filter(|_| updated > 0 && updated >= self.source_floor && updated >= self.latest_timestamp
            && updated <= unix.saturating_add(5000));

        if p.is_playing != self.playing && self.manual_anchor.is_some() {
            self.manual_anchor = Some((self.position(now), now));
        }
        self.playing = p.is_playing;
        if let Some(mut seek) = self.seek.take().filter(|seek| now < seek.until || seek.first.is_some()) {
            if let Some(raw) = sample.filter(|_| updated >= seek.sent_ms) {
                if let Some((first_raw, first_ms)) = seek.first {
                    let elapsed = (updated - first_ms) as f64 / 1000.;
                    let step = raw - first_raw;
                    let consecutive = step >= 0. && (!self.playing || step > 0.)
                        && step <= elapsed * rate.clamp(0., 32.) + 0.35;
                    if elapsed > 0. && (consecutive || (now >= seek.until && step != 0.)) {
                        // Establish the new clock at the sample itself. Do not
                        // age a seek readback while the player finishes buffering.
                        self.timeline = SampledTimeline::default();
                        return self.accept_sample(Some(raw), updated, updated, now, rate);
                    }
                } else if crate::netease_control::acknowledged(seek.target, raw, self.playing, seek.sent_ms, updated, unix) {
                    self.timeline.hold_at(raw, now);
                    self.latest_timestamp = self.latest_timestamp.max(updated);
                    seek.first = Some((raw, updated));
                }
            }
            self.seek = Some(seek);
            return self.position(now);
        }
        self.accept_sample(sample, updated, unix, now, rate)
    }

    fn accept_sample(&mut self, sample: Option<f64>, updated: i64, unix: i64, now: f64, rate: f64) -> f64 {
        if let Some(raw) = sample {
            self.latest_timestamp = self.latest_timestamp.max(updated);
            self.manual_anchor = None;
            if self.source == TimingSource::Smtc {
                self.timeline.observe(Some((raw, updated)), self.playing, rate, unix, now);
            } else {
                // Native/transport positions are sampled cursors. A new poll
                // time does not prove that audio advanced since the raw value.
                self.timeline.hold_at(raw, now);
            }
        } else {
            self.timeline.hold(now, self.duration);
        }
        self.local = sample.is_none();
        self.status = if self.manual_anchor.is_some() {
            "本地计时 · 已校准"
        } else if self.local {
            "播放器未提供有效进度"
        } else {
            match self.source {
                TimingSource::Smtc => "系统时间轴",
                TimingSource::Netease => "网易云实时进度",
                TimingSource::Qq => "QQ 音乐本机进度",
            }
        }.into();
        self.position(now)
    }

    pub fn synchronize(&mut self, seconds: f64, now: f64) {
        if !self.identity.is_empty() && self.local && (0.0..=86400.).contains(&seconds) {
            self.manual_anchor = Some((seconds, now));
            self.status = "本地计时 · 已校准".into();
        }
    }

    pub fn position(&mut self, now: f64) -> f64 {
        let limit = if self.duration > 0. { self.duration } else { 86400. };
        if let Some((seconds, anchor)) = self.manual_anchor {
            return (seconds + if self.playing { (now - anchor).max(0.) } else { 0. }).min(limit);
        }
        self.timeline.position(now, limit)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use lyric_core::models::Track;
    use std::time::Duration;

    fn playback(title: &str, seconds: f64) -> Playback {
        let position = Duration::from_secs_f64(seconds);
        let mut p = Playback::playing(
            Track::new(title, title, "artist", "", "Netease", Duration::from_secs(180)),
            position,
        );
        p.raw_position = Some(position);
        p
    }

    #[test]
    fn repeated_paused_timestamp_does_not_count_pause_time() {
        let mut c = PlaybackClock::default();
        let mut p = playback("song", 5.);
        let source = TimingSource::Smtc;
        assert_eq!(c.observe(&p, 1000, 1000, 0., 1., source), 5.);
        p.is_playing = false;
        assert_eq!(c.observe(&p, 1000, 2000, 1., 1., source), 6.);
        assert_eq!(c.observe(&p, 1000, 10000, 9., 1., source), 6.);
        p.is_playing = true;
        assert_eq!(c.observe(&p, 1000, 11000, 10., 1., source), 6.);
        assert_eq!(c.observe(&p, 1000, 12000, 11., 1., source), 7.);
    }

    #[test]
    fn measured_sources_follow_stalls_seeks_pause_and_speed_without_extrapolating() {
        for source in [TimingSource::Netease, TimingSource::Qq] {
            let mut c = PlaybackClock::default();
            let mut p = playback("song", 5.);
            assert_eq!(c.observe(&p, 1000, 1400, 0.4, 0.5, source), 5.);
            assert_eq!(c.position(10.), 5.);
            assert_eq!(c.observe(&p, 11000, 11000, 10., 2., source), 5.);
            p.raw_position = Some(Duration::from_secs(72));
            assert_eq!(c.observe(&p, 12000, 12000, 11., 2., source), 72.);
            p.is_playing = false;
            p.raw_position = Some(Duration::ZERO);
            assert_eq!(c.observe(&p, 13000, 13000, 12., 2., source), 0.);
            assert_eq!(c.position(100.), 0.);
            p.is_playing = true;
            p.raw_position = Some(Duration::from_millis(500));
            assert_eq!(c.observe(&p, 102000, 102200, 101.2, 0.5, source), 0.5);
        }
    }

    #[test]
    fn source_changes_clear_old_anchors_and_missing_time_holds() {
        let mut c = PlaybackClock::default();
        let mut p = playback("song", 40.);
        assert_eq!(c.observe(&p, 1000, 1000, 0., 1., TimingSource::Smtc), 40.);
        p.raw_position = Some(Duration::from_secs(10));
        assert_eq!(c.observe(&p, 2000, 2000, 1., 1., TimingSource::Netease), 10.);
        p.raw_position = None;
        assert_eq!(c.observe(&p, 0, 3000, 2., 0.5, TimingSource::Smtc), 10.);
        p.raw_position = Some(Duration::from_secs(40));
        assert_eq!(c.observe(&p, 1000, 4000, 3., 0.5, TimingSource::Smtc), 10.);
        assert_eq!(c.position(100.), 10.);
        assert!(c.local);
        let mut next = playback("next", 80.);
        next.raw_position = Some(Duration::from_secs(900));
        assert_eq!(c.observe(&next, 0, 101000, 100., 1., TimingSource::Smtc), 0.);
        assert_eq!(c.position(200.), 0.);
        next.raw_position = Some(Duration::from_secs(2));
        assert_eq!(c.observe(&next, 201000, 201000, 200., 0.5, TimingSource::Smtc), 2.);
        assert_eq!(c.position(210.), 7.);
    }

    #[test]
    fn seek_waits_for_matching_readback_without_aging_the_new_position() {
        for source in [TimingSource::Smtc, TimingSource::Netease] {
            let mut clock = PlaybackClock::default();
            let mut p = playback("song", 80.);
            clock.observe(&p, 1000, 1000, 0., 1., source);
            clock.begin_seek(10., 2000, 1.);
            let held = clock.position(1.);
            assert_eq!(clock.observe(&p, 1980, 2200, 1.2, 1., source), held);
            p.raw_position = Some(Duration::from_secs(10));
            assert_eq!(clock.observe(&p, 2100, 2350, 1.35, 1., source), 10.);
            assert_eq!(clock.position(1.7), 10.);
            p.raw_position = Some(Duration::from_secs_f64(10.2));
            assert_eq!(clock.observe(&p, 2350, 2700, 1.7, 1., source), 10.2);
        }
    }

    #[test]
    fn seek_buffering_timeout_does_not_add_wait_time_to_lyrics() {
        let mut clock = PlaybackClock::default();
        let source = TimingSource::Smtc;
        let mut song = playback("song", 80.);
        clock.observe(&song, 1000, 1000, 0., 1., source);
        clock.begin_seek(10., 2000, 1.);
        song.raw_position = Some(Duration::from_secs(10));
        assert_eq!(clock.observe(&song, 2100, 2200, 1.2, 1., source), 10.);
        assert_eq!(clock.observe(&song, 2100, 6000, 5., 1., source), 10.);
        assert_eq!(clock.observe(&song, 6100, 6300, 5.3, 1., source), 10.);
        song.raw_position = Some(Duration::from_millis(10100));
        assert_eq!(clock.observe(&song, 6200, 6600, 5.6, 1., source), 10.1);
    }

    #[test]
    fn second_seek_replaces_the_buffering_target() {
        let mut clock = PlaybackClock::default();
        let source = TimingSource::Netease;
        let mut song = playback("song", 80.);
        clock.observe(&song, 1000, 1000, 0., 1., source);
        clock.begin_seek(60., 2000, 1.);
        clock.begin_seek(10., 2100, 1.1);
        song.raw_position = Some(Duration::from_secs(60));
        assert_eq!(clock.observe(&song, 2200, 2200, 1.2, 1., source), 80.);
        song.raw_position = Some(Duration::from_secs(10));
        assert_eq!(clock.observe(&song, 2300, 2300, 1.3, 1., source), 10.);
    }

    #[test]
    fn older_native_sample_cannot_reset_the_cursor_after_seek_readback() {
        let mut clock = PlaybackClock::default();
        let mut sample = playback("song", 80.);
        let source = TimingSource::Netease;
        clock.observe(&sample, 1000, 1000, 0., 1., source);
        clock.begin_seek(10., 2000, 1.);
        sample.raw_position = Some(Duration::from_millis(10042));
        assert_eq!(clock.observe(&sample, 2042, 2045, 1.045, 1., source), 10.042);
        sample.raw_position = Some(Duration::from_millis(10090));
        assert_eq!(clock.observe(&sample, 2090, 2110, 1.110, 1., source), 10.09);
        sample.raw_position = Some(Duration::from_secs(80));
        assert_eq!(clock.observe(&sample, 1990, 2120, 1.120, 1., source), 10.09);
    }
}
