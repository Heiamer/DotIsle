package desktop

import (
	"encoding/json"
	"sync"
	"sync/atomic"
	"testing"
)

func sampleMusicState(track, artist string, playing bool, pos float64) map[string]any {
	return map[string]any{
		"settings": map[string]any{
			"WidgetSystemEnabled": true,
			"WeatherCity":         "Shanghai",
			"UnrelatedField":      "ignored-by-desktop-widgets",
		},
		"desktopWidgets": []any{
			map[string]any{"id": "w-music", "kind": "music", "size": "medium", "x": 100.0, "y": 120.0},
		},
		"media": map[string]any{
			"title":    track,
			"artist":   artist,
			"playing":  playing,
			"duration": 216.0,
			"position": pos,
		},
		"systemMetrics": map[string]any{
			"cpuPercent":    18.5,
			"memoryPercent": 42.0,
		},
		"weather": map[string]any{
			"temp":      23.0,
			"condition": "Clear",
		},
		"processId":  float64(4242),
		"artworkB64": "ignored-large-artwork-payload",
	}
}

func TestSnapshotDeduplicatorZeroDuplicatePushOnIdenticalSnapshots(t *testing.T) {
	var dedup SnapshotDeduplicator

	state := sampleMusicState("夜曲", "周杰伦", true, 42.0)
	raw, changed, err := dedup.PreparePush(state)
	if err != nil {
		t.Fatalf("first PreparePush failed: %v", err)
	}
	if !changed || len(raw) == 0 || raw[len(raw)-1] != '\n' {
		t.Fatalf("expected initial push with newline-delimited JSON, got changed=%v len=%d", changed, len(raw))
	}

	// Verify normalized payload excludes unrelated top-level and settings keys.
	var decoded map[string]any
	if err := json.Unmarshal(raw, &decoded); err != nil {
		t.Fatalf("unmarshal pushed snapshot: %v", err)
	}
	if _, leaked := decoded["artworkB64"]; leaked {
		t.Fatalf("unrelated top-level field leaked into desktop snapshot")
	}
	if s, ok := decoded["settings"].(map[string]any); !ok || s["WeatherCity"] != "Shanghai" || s["UnrelatedField"] != nil {
		t.Fatalf("unexpected settings payload: %#v", decoded["settings"])
	}

	// Repeating identical snapshots (even with unrelated fields changing) must produce zero pushes.
	for i := 0; i < 50; i++ {
		dup := sampleMusicState("夜曲", "周杰伦", true, 42.0)
		dup["artworkB64"] = "mutated-artwork-tick"
		dup["settings"].(map[string]any)["UnrelatedField"] = i
		dupRaw, dupChanged, dupErr := dedup.PreparePush(dup)
		if dupErr != nil {
			t.Fatalf("tick %d PreparePush failed: %v", i, dupErr)
		}
		if dupChanged || dupRaw != nil {
			t.Fatalf("tick %d expected zero push for identical normalized snapshot, got changed=%v len=%d", i, dupChanged, len(dupRaw))
		}
	}
}

func TestSnapshotDeduplicatorPushesImmediatelyOnAnyKeyFieldChange(t *testing.T) {
	var dedup SnapshotDeduplicator

	base := sampleMusicState("晴天", "周杰伦", true, 10.0)
	if _, changed, err := dedup.PreparePush(base); err != nil || !changed {
		t.Fatalf("initial push failed: changed=%v err=%v", changed, err)
	}

	mutations := []struct {
		name   string
		mutate func(m map[string]any)
	}{
		{"media.title", func(m map[string]any) { m["media"].(map[string]any)["title"] = "七里香" }},
		{"media.playing", func(m map[string]any) { m["media"].(map[string]any)["playing"] = false }},
		{"media.position", func(m map[string]any) { m["media"].(map[string]any)["position"] = 11.0 }},
		{"settings.WeatherCity", func(m map[string]any) { m["settings"].(map[string]any)["WeatherCity"] = "Beijing" }},
		{"settings.DesktopWidgetGlass", func(m map[string]any) {
			m["settings"].(map[string]any)["DesktopWidgetGlass"] = map[string]any{"backdropMode": "live", "refraction": 0.85}
		}},
		{"systemMetrics.cpuPercent", func(m map[string]any) { m["systemMetrics"].(map[string]any)["cpuPercent"] = 25.0 }},
		{"weather.temp", func(m map[string]any) { m["weather"].(map[string]any)["temp"] = 24.0 }},
		{"desktopWidgets.x", func(m map[string]any) { m["desktopWidgets"].([]any)[0].(map[string]any)["x"] = 200.0 }},
		{"timers.added", func(m map[string]any) { m["timers"] = []any{map[string]any{"id": "t1", "remaining": 60.0}} }},
		{"todos.added", func(m map[string]any) { m["todos"] = []any{map[string]any{"id": "td1", "done": true}} }},
		{"aiQuota.added", func(m map[string]any) { m["aiQuota"] = map[string]any{"percent": 82.0} }},
		{"processId.changed", func(m map[string]any) { m["processId"] = float64(9999) }},
		{"displays.added", func(m map[string]any) {
			m["displays"] = []any{map[string]any{"id": "disp-2", "device": `\\.\DISPLAY2`, "primary": false}}
		}},
		{"settings.Animation", func(m map[string]any) { m["settings"].(map[string]any)["Animation"] = false }},
		{"settings.ReduceMotionEnabled", func(m map[string]any) { m["settings"].(map[string]any)["ReduceMotionEnabled"] = true }},
	}

	// Verify BuildWidgetSnapshot does not fabricate Animation/ReduceMotionEnabled when absent,
	// and forwards displays/Animation/ReduceMotionEnabled verbatim when present.
	absent := BuildWidgetSnapshot(map[string]any{"settings": map[string]any{"WeatherCity": "Shanghai"}})
	absentSettings := absent["settings"].(map[string]any)
	if _, ok := absentSettings["Animation"]; ok {
		t.Fatalf("Animation must not be fabricated when absent")
	}
	if _, ok := absentSettings["ReduceMotionEnabled"]; ok {
		t.Fatalf("ReduceMotionEnabled must not be fabricated when absent")
	}
	if _, ok := absent["displays"]; ok {
		t.Fatalf("displays must not be fabricated when absent")
	}
	present := BuildWidgetSnapshot(map[string]any{
		"displays": []any{map[string]any{"id": "disp-1", "device": `\\.\DISPLAY1`}},
		"settings": map[string]any{
			"WeatherCity":         "Shanghai",
			"Animation":           false,
			"ReduceMotionEnabled": true,
		},
	})
	presentSettings := present["settings"].(map[string]any)
	if presentSettings["Animation"] != false || presentSettings["ReduceMotionEnabled"] != true {
		t.Fatalf("expected Animation=false and ReduceMotionEnabled=true forwarded, got %#v", presentSettings)
	}
	if displays, ok := present["displays"].([]any); !ok || len(displays) != 1 {
		t.Fatalf("expected displays array forwarded, got %#v", present["displays"])
	}

	for _, tc := range mutations {
		state := sampleMusicState("晴天", "周杰伦", true, 10.0)
		// Reset to known baseline first.
		_, _, _ = dedup.PreparePush(state)

		mutated := sampleMusicState("晴天", "周杰伦", true, 10.0)
		tc.mutate(mutated)
		raw, changed, err := dedup.PreparePush(mutated)
		if err != nil {
			t.Fatalf("%s: unexpected error: %v", tc.name, err)
		}
		if !changed || len(raw) == 0 {
			t.Fatalf("%s: expected immediate push on key field mutation", tc.name)
		}
	}
}

func TestSnapshotDeduplicatorForcesSyncAfterConnectionReset(t *testing.T) {
	var dedup SnapshotDeduplicator

	state := sampleMusicState("稻香", "周杰伦", true, 30.0)
	if _, changed, err := dedup.PreparePush(state); err != nil || !changed {
		t.Fatalf("first push failed: changed=%v err=%v", changed, err)
	}
	if _, changed, err := dedup.PreparePush(state); err != nil || changed {
		t.Fatalf("second identical push should be suppressed: changed=%v err=%v", changed, err)
	}

	// Simulate worker disconnect / reconnect via Reset().
	dedup.Reset()

	raw, changed, err := dedup.PreparePush(state)
	if err != nil {
		t.Fatalf("post-reset push failed: %v", err)
	}
	if !changed || len(raw) == 0 {
		t.Fatalf("expected forced resync after Reset() even with identical snapshot")
	}

	// Subsequent identical snapshot after resync is deduplicated again.
	if _, changedAgain, err := dedup.PreparePush(state); err != nil || changedAgain {
		t.Fatalf("expected deduplication to resume after post-reset sync")
	}
}

func TestSnapshotDeduplicatorConcurrentAccessRaceFree(t *testing.T) {
	var dedup SnapshotDeduplicator
	const workers = 8
	const iters = 200

	var pushed atomic.Int64
	var wg sync.WaitGroup
	wg.Add(workers)
	for g := 0; g < workers; g++ {
		go func(id int) {
			defer wg.Done()
			for i := 0; i < iters; i++ {
				if i%40 == 0 && id == 0 {
					dedup.Reset()
				}
				state := sampleMusicState("夜的第七章", "周杰伦", true, float64(i%5))
				raw, changed, err := dedup.PreparePush(state)
				if err != nil {
					t.Errorf("worker %d iter %d error: %v", id, i, err)
					return
				}
				if changed {
					if len(raw) == 0 {
						t.Errorf("worker %d iter %d changed=true with empty raw", id, i)
						return
					}
					pushed.Add(1)
				}
			}
		}(g)
	}
	wg.Wait()

	if pushed.Load() == 0 {
		t.Fatalf("expected at least one pushed snapshot under concurrent workload")
	}
}
