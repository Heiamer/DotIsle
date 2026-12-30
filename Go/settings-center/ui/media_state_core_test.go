package ui

import "testing"

func TestParseMediaControlStateAndLabels(t *testing.T) {
	// 1. Nil state -> zero fake capabilities or sessions
	empty := ParseMediaControlState(nil)
	if empty.HasTrack || empty.CanSeek || empty.CanChangeRepeat || empty.CanChangeShuffle || len(empty.Sessions) != 0 {
		t.Fatalf("expected empty state with zero fake capabilities, got %+v", empty)
	}

	// 2. Live state with multi-session, lock, capabilities, and honest seekStatus
	root := map[string]any{
		"media": map[string]any{
			"title":            "稻香",
			"artist":           "周杰伦",
			"source":           "cloudmusic.exe",
			"playing":          true,
			"canSeek":          false,
			"seekStatus":       "播放器尚未提供静默进度通道",
			"repeatMode":       "track",
			"canChangeRepeat":  true,
			"shuffleActive":    true,
			"canChangeShuffle": false,
			"sessionCount":     float64(2),
			"sessionIndex":     float64(0),
			"sessionLocked":    true,
			"lockedSessionKey": "cloudmusic.exe",
			"sessions": []any{
				map[string]any{
					"stableKey":   "cloudmusic.exe",
					"sourceAppId": "cloudmusic.exe",
					"title":       "稻香",
					"playing":     true,
					"isSelected":  true,
				},
				map[string]any{
					"stableKey":   "spotify.exe",
					"sourceAppId": "Spotify.exe",
					"title":       "Track B",
					"playing":     false,
					"isSelected":  false,
				},
			},
		},
	}

	st := ParseMediaControlState(root)
	if !st.HasTrack || !st.Playing || st.CanSeek {
		t.Fatalf("unexpected playback flags: %+v", st)
	}
	if st.SeekStatus != "播放器尚未提供静默进度通道" {
		t.Fatalf("unexpected seekStatus: %q", st.SeekStatus)
	}
	if !st.CanChangeRepeat || st.CanChangeShuffle || st.RepeatMode != "track" || !st.ShuffleActive {
		t.Fatalf("unexpected repeat/shuffle capabilities: %+v", st)
	}
	if !st.SessionLocked || st.LockedSessionKey != "cloudmusic.exe" || len(st.Sessions) != 2 {
		t.Fatalf("unexpected session lock/list: %+v", st)
	}
	if RepeatModeLabel(st.RepeatMode) != "单曲循环" {
		t.Fatalf("unexpected RepeatModeLabel: %q", RepeatModeLabel(st.RepeatMode))
	}
	if got := SessionDisplayLabel(st.Sessions[0]); got != "网易云音乐 · 播放中" {
		t.Fatalf("unexpected SessionDisplayLabel[0]: %q", got)
	}
	if got := SessionDisplayLabel(st.Sessions[1]); got != "Spotify" {
		t.Fatalf("unexpected SessionDisplayLabel[1]: %q", got)
	}
}
