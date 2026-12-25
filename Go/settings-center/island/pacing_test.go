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
	state := map[string]any{}
	if pollInterval(state) != 600*time.Millisecond {
		t.Fatal("idle cadence")
	}
	state["timers"] = []any{map[string]any{"running": true}}
	if pollInterval(state) != 150*time.Millisecond {
		t.Fatal("timer cadence")
	}
	state["isPlaying"] = true
	if pollInterval(state) != 90*time.Millisecond {
		t.Fatal("playback lost original cadence")
	}
	state["foregroundFullscreen"] = true
	if pollInterval(state) != 500*time.Millisecond {
		t.Fatal("fullscreen playback still wakes the center at the lyric rate")
	}
	state["foregroundFullscreen"] = false
	if pollInterval(state) != 90*time.Millisecond {
		t.Fatal("playback did not resume after fullscreen")
	}
}

func TestPollIntervalForContextAdaptiveBackgroundCadence(t *testing.T) {
	playing := map[string]any{"isPlaying": true}
	timer := map[string]any{"timers": []any{map[string]any{"running": true}}}
	idle := map[string]any{}
	fullscreen := map[string]any{"isPlaying": true, "foregroundFullscreen": true}
	withWidgetsPlaying := map[string]any{
		"isPlaying":      true,
		"desktopWidgets": []any{map[string]any{"id": "w1", "kind": "clock"}},
	}
	withWidgetsTimer := map[string]any{
		"timers":         []any{map[string]any{"running": true}},
		"desktopWidgets": []any{map[string]any{"id": "w1", "kind": "clock"}},
	}
	withWidgetsIdle := map[string]any{
		"desktopWidgets": []any{map[string]any{"id": "w1", "kind": "clock"}},
	}

	// Visible window keeps full foreground responsiveness.
	if got := PollIntervalForContext(playing, PumpContext{WindowVisible: true}); got != 90*time.Millisecond {
		t.Fatalf("visible playing = %v, want 90ms", got)
	}
	if got := PollIntervalForContext(idle, PumpContext{WindowVisible: true}); got != 600*time.Millisecond {
		t.Fatalf("visible idle = %v, want 600ms", got)
	}

	// Hidden window with active WebSocket subscriber retains foreground cadence.
	if got := PollIntervalForContext(playing, PumpContext{HasSubscribers: true}); got != 90*time.Millisecond {
		t.Fatalf("hidden with subscriber playing = %v, want 90ms", got)
	}

	// Hidden window, no subscribers, no desktop widgets -> deep 5s background sleep.
	bg := PumpContext{WindowVisible: false, HasSubscribers: false}
	if got := PollIntervalForContext(playing, bg); got != 5*time.Second {
		t.Fatalf("hidden no-widget playing = %v, want 5s", got)
	}
	if got := PollIntervalForContext(timer, bg); got != 5*time.Second {
		t.Fatalf("hidden no-widget timer = %v, want 5s", got)
	}
	if got := PollIntervalForContext(idle, bg); got != 5*time.Second {
		t.Fatalf("hidden no-widget idle = %v, want 5s", got)
	}

	// Hidden window in fullscreen -> 2s cadence.
	if got := PollIntervalForContext(fullscreen, bg); got != 2*time.Second {
		t.Fatalf("hidden fullscreen = %v, want 2s", got)
	}

	// Hidden window with active desktop widgets -> bounded background cadence (500ms active, 2s idle).
	if got := PollIntervalForContext(withWidgetsPlaying, bg); got != 500*time.Millisecond {
		t.Fatalf("hidden with-widgets playing = %v, want 500ms", got)
	}
	if got := PollIntervalForContext(withWidgetsTimer, bg); got != 500*time.Millisecond {
		t.Fatalf("hidden with-widgets timer = %v, want 500ms", got)
	}
	if got := PollIntervalForContext(withWidgetsIdle, bg); got != 2*time.Second {
		t.Fatalf("hidden with-widgets idle = %v, want 2s", got)
	}
}

func TestPumpControlStateTransitionsAndNilSafety(t *testing.T) {
	var nilCtrl *PumpControl
	if ctx := nilCtrl.Context(); !ctx.WindowVisible || ctx.HasSubscribers {
		t.Fatalf("nil PumpControl context = %+v, want WindowVisible=true", ctx)
	}
	nilCtrl.SetWindowVisible(false)
	nilCtrl.SetHasSubscribers(true)
	nilCtrl.Wake()
	nilCtrl.Close()

	ctrl := NewPumpControl(false)
	defer ctrl.Close()
	if ctx := ctrl.Context(); ctx.WindowVisible || ctx.HasSubscribers {
		t.Fatalf("initial PumpControl context = %+v, want all false", ctx)
	}
	ctrl.SetWindowVisible(true)
	if ctx := ctrl.Context(); !ctx.WindowVisible {
		t.Fatalf("expected WindowVisible=true after SetWindowVisible(true)")
	}
	ctrl.SetHasSubscribers(true)
	if ctx := ctrl.Context(); !ctx.HasSubscribers {
		t.Fatalf("expected HasSubscribers=true after SetHasSubscribers(true)")
	}
	ctrl.SetWindowVisible(false)
	ctrl.SetHasSubscribers(false)
	if ctx := ctrl.Context(); ctx.WindowVisible || ctx.HasSubscribers {
		t.Fatalf("expected all false after reset, got %+v", ctx)
	}
	ctrl.Close()
	ctrl.Close() // idempotent
}
