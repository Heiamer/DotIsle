package island

import (
	"testing"
	"time"
)

func TestSnapshotFilteringKeepsNavigationAndLyrics(t *testing.T) {
	before := map[string]any{"renderFrames": float64(1), "title": "歌曲", "pendingRequestId": float64(1), "musicPreview": map[string]any{"lyricFrame": "第一句"}}
	next := map[string]any{"renderFrames": float64(9), "title": "歌曲", "pendingRequestId": float64(1), "musicPreview": map[string]any{"lyricFrame": "第一句"}}
	if !sameSnapshot(before, next) {
		t.Fatal("renderer-only counters caused a redraw")
	}
	next["pendingRequestId"] = float64(2)
	if sameSnapshot(before, next) {
		t.Fatal("repeated destination request suppressed")
	}
	next["pendingRequestId"] = float64(1)
	next["musicPreview"] = map[string]any{"lyricFrame": "第二句"}
	if sameSnapshot(before, next) {
		t.Fatal("lyric update suppressed")
	}
	delete(next, "title")
	if sameSnapshot(before, next) {
		t.Fatal("removed field suppressed")
	}
}

func TestAdaptivePollingKeepsPlaybackAndTimerCadence(t *testing.T) {
	visible := PollActivity{WindowVisible: true}
	hidden := PollActivity{}
	state := map[string]any{}
	if got := pollInterval(state, visible); got != 5*time.Second {
		t.Fatalf("visible idle cadence: got %v, want 5s", got)
	}
	if got := pollInterval(state, hidden); got != 30*time.Second {
		t.Fatalf("hidden idle cadence: got %v, want 30s", got)
	}
	state["timers"] = []any{map[string]any{"running": true}}
	if got := pollInterval(state, visible); got != 150*time.Millisecond {
		t.Fatalf("timer cadence: got %v, want 150ms", got)
	}
	state["isPlaying"] = true
	if got := pollInterval(state, visible); got != 90*time.Millisecond {
		t.Fatalf("playback lost original cadence: got %v, want 90ms", got)
	}
	state["foregroundFullscreen"] = true
	if got := pollInterval(state, visible); got != 5*time.Second {
		t.Fatalf("visible fullscreen cadence: got %v, want 5s", got)
	}
	if got := pollInterval(state, hidden); got != 30*time.Second {
		t.Fatalf("hidden fullscreen cadence: got %v, want 30s", got)
	}
	state["foregroundFullscreen"] = false
	if got := pollInterval(state, visible); got != 90*time.Millisecond {
		t.Fatalf("playback did not resume after fullscreen: got %v, want 90ms", got)
	}
}
