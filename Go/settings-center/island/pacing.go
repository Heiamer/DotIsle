package island

import (
	"time"
)

// Parsed snapshots are immutable. Only the unused render counter is excluded;
// lyrics, commands, errors, settings and pending navigation always participate.
func sameSnapshot(previous, next map[string]any) bool {
	return sameSnapshotMap(previous, next)
}

func pollInterval(state map[string]any) time.Duration {
	if state["foregroundFullscreen"] == true {
		return 500 * time.Millisecond
	}
	if playing, _ := state["isPlaying"].(bool); playing {
		return 90 * time.Millisecond
	}
	if timers, ok := state["timers"].([]any); ok {
		for _, raw := range timers {
			if item, ok := raw.(map[string]any); ok && item["running"] == true {
				return 150 * time.Millisecond
			}
		}
	}
	return 600 * time.Millisecond
}

// PumpContext describes whether any active consumer needs high-frequency
// state updates from the native island pipe.
type PumpContext struct {
	WindowVisible  bool
	HasSubscribers bool
}

func hasRunningTimer(state map[string]any) bool {
	timers, ok := state["timers"].([]any)
	if !ok {
		return false
	}
	for _, raw := range timers {
		if item, ok := raw.(map[string]any); ok && item["running"] == true {
			return true
		}
	}
	return false
}

func hasDesktopWidgets(state map[string]any) bool {
	widgets, ok := state["desktopWidgets"].([]any)
	return ok && len(widgets) > 0
}

// PollIntervalForContext chooses the state-pump polling interval based on both
// island activity and whether the control center window or any local API
// WebSocket subscriber is actively observing snapshots.
//
// The native island still signals Local\DotIsle.SettingsWake.<pipe> on lyric
// frames, commands, and pending navigation requests, and PumpControl signals
// its local wake event immediately when WindowVisible or HasSubscribers
// changes, so longer background intervals do not add wake latency.
func PollIntervalForContext(state map[string]any, ctx PumpContext) time.Duration {
	if ctx.WindowVisible || ctx.HasSubscribers {
		return pollInterval(state)
	}
	if state["foregroundFullscreen"] == true {
		return 2 * time.Second
	}
	if !hasDesktopWidgets(state) {
		return 5 * time.Second
	}
	if playing, _ := state["isPlaying"].(bool); playing {
		return 500 * time.Millisecond
	}
	if hasRunningTimer(state) {
		return 500 * time.Millisecond
	}
	return 2 * time.Second
}

// ShouldReleaseIdleConnBeforeSleep reports whether the state pump should
// proactively send a graceful close and release its persistent Named Pipe
// connection before sleeping for delay. When delay >= idleTTL (e.g. 5s hidden
// background sleep >= 3.5s DefaultIdleTTL), the cached connection would expire
// before the next poll anyway, so releasing it immediately frees the server
// pipe slot without adding any reconnect overhead.
func ShouldReleaseIdleConnBeforeSleep(delay, idleTTL time.Duration) bool {
	return idleTTL > 0 && delay >= idleTTL
}

// ShouldReleasePipeBeforeSleep reports whether the state pump should
// proactively send a graceful close and release its persistent Named Pipe
// connection before sleeping for delay. Any background sleep (hidden window
// with no active subscribers) or any non-high-frequency poll delay >= 400ms
// yields the pipe immediately so external callers are never starved.
func ShouldReleasePipeBeforeSleep(delay time.Duration, ctx PumpContext) bool {
	if !ctx.WindowVisible && !ctx.HasSubscribers {
		return true
	}
	return delay >= 400*time.Millisecond
}
