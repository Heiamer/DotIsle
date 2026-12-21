package island

import (
	"bufio"
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"net"
	"sync"
	"sync/atomic"
	"testing"
	"time"
)

func buildPopulatedSnapshot(rev uint64, line string) map[string]any {
	todos := make([]any, 12)
	for i := range todos {
		todos[i] = map[string]any{
			"id":        fmt.Sprintf("todo-%d", i),
			"title":     fmt.Sprintf("待办事项 %d", i),
			"content":   fmt.Sprintf("测试内容 %d", i),
			"date":      "2026-12-20",
			"time":      "09:30",
			"completed": false,
			"daily":     i%3 == 0,
		}
	}
	rules := make([]any, 6)
	for i := range rules {
		rules[i] = map[string]any{
			"id":               fmt.Sprintf("rule-%d", i),
			"name":             fmt.Sprintf("规则 %d", i),
			"message":          fmt.Sprintf("休息提醒 %d", i),
			"executablePath":   fmt.Sprintf(`C:\Apps\Tool%d.exe`, i),
			"trigger":          "enter",
			"cooldownMinutes":  float64(15),
			"thresholdMinutes": float64(30),
			"enabled":          true,
			"todayMs":          float64(12000),
		}
	}
	timers := make([]any, 3)
	for i := range timers {
		timers[i] = map[string]any{
			"id":        fmt.Sprintf("clock-%d", i),
			"mode":      "countdown",
			"name":      fmt.Sprintf("计时器 %d", i),
			"running":   false,
			"elapsedMs": float64(0),
			"clock":     "05:00",
			"progress":  float64(0),
		}
	}
	notifications := make([]any, 200)
	for i := range notifications {
		notifications[i] = map[string]any{
			"id":      fmt.Sprintf("h-%d", i),
			"kind":    "notice",
			"appId":   "com.example.app",
			"appName": "测试应用",
			"title":   fmt.Sprintf("通知标题 %d", i),
			"body":    fmt.Sprintf("通知正文内容 %d", i),
			"date":    "2026-12-20",
			"clock":   "10:00",
		}
	}
	return map[string]any{
		"success":             true,
		"version":             "5.6.2",
		"processId":           float64(4242),
		"isPlaying":           true,
		"title":               "Afterglow",
		"artist":              "DotIsle",
		"currentLine":         line,
		"renderFrames":        float64(100),
		"stateRevision":       float64(rev),
		"todos":               todos,
		"appRules":            rules,
		"timers":              timers,
		"notificationHistory": notifications,
	}
}

func startMockPipeServer(t testing.TB, handler func(conn net.Conn)) (func(string) (pipeConn, error), *atomic.Int64) {
	t.Helper()
	var dials atomic.Int64
	dial := func(string) (pipeConn, error) {
		dials.Add(1)
		c1, c2 := net.Pipe()
		go func() {
			defer c2.Close()
			handler(c2)
		}()
		return c1, nil
	}
	return dial, &dials
}

func TestPersistentPipeReusesConnectionAndReconnects(t *testing.T) {
	var serverRev atomic.Uint64
	serverRev.Store(1)
	var disconnectAfterFirst atomic.Bool
	disconnectAfterFirst.Store(true)

	dial, dials := startMockPipeServer(t, func(conn net.Conn) {
		reader := bufio.NewReader(conn)
		handled := 0
		for {
			line, err := reader.ReadBytes('\n')
			if err != nil {
				return
			}
			var req map[string]any
			if err := json.Unmarshal(line, &req); err != nil {
				return
			}
			handled++
			rev := serverRev.Load()
			var resp map[string]any
			if val, ok := req["value"].(map[string]any); ok {
				if since, ok := val["sinceRevision"].(float64); ok && uint64(since) == rev {
					resp = map[string]any{"success": true, "unchanged": true, "stateRevision": float64(rev)}
				}
			}
			if resp == nil {
				resp = buildPopulatedSnapshot(rev, "晚风经过海岸")
			}
			b, _ := json.Marshal(resp)
			b = append(b, '\n')
			if _, err := conn.Write(b); err != nil {
				return
			}
			if disconnectAfterFirst.Load() && handled == 2 {
				// Simulate a server disconnect after 2 requests on the first connection.
				disconnectAfterFirst.Store(false)
				return
			}
		}
	})

	client := newPipeClient(dial, func() time.Duration { return 2 * time.Second })
	defer client.close()

	var tracker pollTracker
	reqFn := func(cmd string, val any) (map[string]any, json.RawMessage, error) {
		return client.requestRaw("test-pipe", cmd, val)
	}

	// Poll 1: initial full snapshot.
	emit1, _, delay1, unchanged1, err := tracker.step(reqFn)
	if err != nil || emit1 == nil || unchanged1 {
		t.Fatalf("poll 1 failed: emit=%v unchanged=%v err=%v", emit1, unchanged1, err)
	}
	if delay1 != 90*time.Millisecond {
		t.Fatalf("expected 90ms playback cadence, got %v", delay1)
	}
	if dials.Load() != 1 {
		t.Fatalf("expected 1 dial after poll 1, got %d", dials.Load())
	}
	if tracker.sameSnapshotCalls != 1 {
		t.Fatalf("expected 1 sameSnapshot call after initial poll, got %d", tracker.sameSnapshotCalls)
	}

	// Poll 2: unchanged reply on the SAME connection; must skip sameSnapshot().
	emit2, _, delay2, unchanged2, err := tracker.step(reqFn)
	if err != nil || emit2 != nil || !unchanged2 {
		t.Fatalf("poll 2 expected unchanged: emit=%v unchanged=%v err=%v", emit2, unchanged2, err)
	}
	if delay2 != 90*time.Millisecond {
		t.Fatalf("unchanged poll lost 90ms playback cadence: got %v", delay2)
	}
	if dials.Load() != 1 {
		t.Fatalf("consecutive state poll reopened pipe: dials=%d", dials.Load())
	}
	if tracker.sameSnapshotCalls != 1 {
		t.Fatalf("unchanged:true did not skip sameSnapshot(): calls=%d", tracker.sameSnapshotCalls)
	}

	// Poll 3: server disconnected after poll 2; client must reconnect cleanly and succeed.
	_, _, _, _, err = tracker.step(reqFn)
	if err != nil {
		t.Fatalf("poll 3 after disconnect failed: %v", err)
	}
	if dials.Load() != 2 {
		t.Fatalf("expected exactly 1 reconnect (2 dials total), got %d", dials.Load())
	}

	// Poll 4 & 5: reuse the reconnected pipe without any further dials.
	for i := 0; i < 2; i++ {
		emit, _, _, unchanged, err := tracker.step(reqFn)
		if err != nil || emit != nil || !unchanged {
			t.Fatalf("poll %d after reconnect expected unchanged: emit=%v unchanged=%v err=%v", i+4, emit, unchanged, err)
		}
	}
	if dials.Load() != 2 {
		t.Fatalf("expected persistent reuse after reconnect (2 dials), got %d", dials.Load())
	}
}

func TestLegacyServerFallbackUsesSameSnapshot(t *testing.T) {
	dial, dials := startMockPipeServer(t, func(conn net.Conn) {
		reader := bufio.NewReader(conn)
		for {
			if _, err := reader.ReadBytes('\n'); err != nil {
				return
			}
			// Legacy response omits stateRevision.
			resp := map[string]any{
				"success":      true,
				"processId":    float64(100),
				"title":        "Legacy",
				"renderFrames": float64(5),
			}
			b, _ := json.Marshal(resp)
			b = append(b, '\n')
			if _, err := conn.Write(b); err != nil {
				return
			}
		}
	})
	client := newPipeClient(dial, func() time.Duration { return 2 * time.Second })
	defer client.close()

	var tracker pollTracker
	reqFn := func(cmd string, val any) (map[string]any, json.RawMessage, error) {
		return client.requestRaw("legacy-pipe", cmd, val)
	}
	emit1, _, _, unchanged1, err := tracker.step(reqFn)
	if err != nil || emit1 == nil || unchanged1 {
		t.Fatalf("legacy poll 1 failed: emit=%v unchanged=%v err=%v", emit1, unchanged1, err)
	}
	emit2, _, _, unchanged2, err := tracker.step(reqFn)
	if err != nil || emit2 != nil || unchanged2 {
		t.Fatalf("legacy poll 2 expected identical suppression via sameSnapshot: emit=%v unchanged=%v err=%v", emit2, unchanged2, err)
	}
	if tracker.sameSnapshotCalls != 2 {
		t.Fatalf("legacy server must fall back to sameSnapshot on every poll, got %d calls", tracker.sameSnapshotCalls)
	}
	if dials.Load() != 1 {
		t.Fatalf("expected 1 persistent dial, got %d", dials.Load())
	}
}

func TestMutationNeverReplayedAfterDelivery(t *testing.T) {
	var writes atomic.Int64
	dial, _ := startMockPipeServer(t, func(conn net.Conn) {
		reader := bufio.NewReader(conn)
		if _, err := reader.ReadBytes('\n'); err == nil {
			writes.Add(1)
		}
		// Close without replying after receiving the mutation bytes.
	})
	client := newPipeClient(dial, func() time.Duration { return 500 * time.Millisecond })
	defer client.close()

	_, err := client.request("mutation-pipe", "todoSave", map[string]any{"title": "once"})
	if err == nil {
		t.Fatal("expected error when server closes before replying")
	}
	if writes.Load() != 1 {
		t.Fatalf("mutation was replayed after delivery: server received %d writes", writes.Load())
	}
}

// BenchmarkStatePollBaseline simulates the pre-fix path: reopening the pipe,
// allocating a fresh 64 KiB bufio.Reader, unmarshaling the full snapshot, and running
// sameSnapshot (reflect.DeepEqual) on every 90 ms poll.
func BenchmarkStatePollBaseline(b *testing.B) {
	fullBytes, _ := json.Marshal(buildPopulatedSnapshot(1, "晚风经过海岸"))
	fullBytes = append(fullBytes, '\n')
	dial, _ := startMockPipeServer(b, func(conn net.Conn) {
		reader := bufio.NewReader(conn)
		if _, err := reader.ReadBytes('\n'); err != nil {
			return
		}
		_, _ = conn.Write(fullBytes)
	})
	previous := buildPopulatedSnapshot(1, "晚风经过海岸")
	b.ReportAllocs()
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		conn, err := dial("bench-baseline")
		if err != nil {
			b.Fatal(err)
		}
		line, _ := json.Marshal(map[string]any{"version": 1, "command": "state", "value": nil})
		line = append(line, '\n')
		_ = conn.SetDeadline(time.Now().Add(2 * time.Second))
		if _, err := conn.Write(line); err != nil {
			_ = conn.Close()
			b.Fatal(err)
		}
		reader := bufio.NewReaderSize(conn, 1<<16)
		resp, err := reader.ReadBytes('\n')
		_ = conn.Close()
		if err != nil {
			b.Fatal(err)
		}
		var out map[string]any
		if err := json.Unmarshal(resp, &out); err != nil {
			b.Fatal(err)
		}
		_ = sameSnapshot(previous, out)
		previous = out
	}
}

// BenchmarkStatePollPersistentUnchanged benchmarks the post-fix path: one persistent
// pipe connection, one reused 64 KiB bufio.Reader, sinceRevision, and unchanged:true
// skipping sameSnapshot (reflect.DeepEqual).
func BenchmarkStatePollPersistentUnchanged(b *testing.B) {
	fullBytes, _ := json.Marshal(buildPopulatedSnapshot(1, "晚风经过海岸"))
	fullBytes = append(fullBytes, '\n')
	unchangedBytes := []byte("{\"success\":true,\"unchanged\":true,\"stateRevision\":1}\n")
	dial, _ := startMockPipeServer(b, func(conn net.Conn) {
		reader := bufio.NewReader(conn)
		for {
			line, err := reader.ReadBytes('\n')
			if err != nil {
				return
			}
			var req map[string]any
			if err := json.Unmarshal(line, &req); err != nil {
				return
			}
			if val, ok := req["value"].(map[string]any); ok {
				if since, ok := val["sinceRevision"].(float64); ok && uint64(since) == 1 {
					if _, err := conn.Write(unchangedBytes); err != nil {
						return
					}
					continue
				}
			}
			if _, err := conn.Write(fullBytes); err != nil {
				return
			}
		}
	})
	client := newPipeClient(dial, func() time.Duration { return 2 * time.Second })
	defer client.close()
	var tracker pollTracker
	reqFn := func(cmd string, val any) (map[string]any, json.RawMessage, error) {
		return client.requestRaw("bench-persistent", cmd, val)
	}
	if _, _, _, _, err := tracker.step(reqFn); err != nil {
		b.Fatal(err)
	}
	b.ReportAllocs()
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		if _, _, _, _, err := tracker.step(reqFn); err != nil {
			b.Fatal(err)
		}
	}
}

func TestPollTrackerPreservesRawJSON(t *testing.T) {
	raw1 := json.RawMessage(`{"success":true,"processId":4242,"stateRevision":1,"title":"First"}`)
	raw2 := json.RawMessage(`{"success":true,"processId":4242,"stateRevision":2,"title":"Second"}`)
	var state1, state2 map[string]any
	if err := json.Unmarshal(raw1, &state1); err != nil {
		t.Fatal(err)
	}
	if err := json.Unmarshal(raw2, &state2); err != nil {
		t.Fatal(err)
	}

	stepNum := 0
	reqFn := func(string, any) (map[string]any, json.RawMessage, error) {
		stepNum++
		switch stepNum {
		case 1:
			return state1, raw1, nil
		case 2:
			return nil, nil, errors.New("pipe down")
		case 3:
			return map[string]any{"success": true, "unchanged": true, "stateRevision": float64(1)}, json.RawMessage(`{"success":true,"unchanged":true,"stateRevision":1}`), nil
		default:
			return state2, raw2, nil
		}
	}

	var tracker pollTracker
	emit1, _, _, unchanged1, err := tracker.step(reqFn)
	if err != nil || unchanged1 || emit1 == nil {
		t.Fatalf("step 1 failed: emit=%v unchanged=%v err=%v", emit1, unchanged1, err)
	}
	if !bytes.Equal(emit1.RawJSON, raw1) {
		t.Fatalf("step 1 RawJSON mismatch: got %q, want %q", emit1.RawJSON, raw1)
	}

	emitErr, _, _, _, err := tracker.step(reqFn)
	if err == nil || emitErr == nil || emitErr.Err != "pipe down" {
		t.Fatalf("step 2 expected error state, got emit=%+v err=%v", emitErr, err)
	}

	// Recovering via unchanged:true must re-emit the previous snapshot with its original RawJSON.
	emitRec, _, _, unchangedRec, err := tracker.step(reqFn)
	if err != nil || !unchangedRec || emitRec == nil {
		t.Fatalf("step 3 recovery failed: emit=%v unchanged=%v err=%v", emitRec, unchangedRec, err)
	}
	if !bytes.Equal(emitRec.RawJSON, raw1) {
		t.Fatalf("step 3 recovered RawJSON mismatch: got %q, want %q", emitRec.RawJSON, raw1)
	}

	// Subsequent changed snapshot must carry the new RawJSON.
	emit2, _, _, unchanged2, err := tracker.step(reqFn)
	if err != nil || unchanged2 || emit2 == nil {
		t.Fatalf("step 4 failed: emit=%v unchanged=%v err=%v", emit2, unchanged2, err)
	}
	if !bytes.Equal(emit2.RawJSON, raw2) {
		t.Fatalf("step 4 RawJSON mismatch: got %q, want %q", emit2.RawJSON, raw2)
	}
}

func TestPollIntervalResidencyBackoff(t *testing.T) {
	playing := map[string]any{"isPlaying": true}
	timerRunning := map[string]any{"timers": []any{map[string]any{"running": true}}}
	idle := map[string]any{}
	fullscreenPlaying := map[string]any{"foregroundFullscreen": true, "isPlaying": true}
	fullscreenIdle := map[string]any{"foregroundFullscreen": true}

	tests := []struct {
		name     string
		state    map[string]any
		activity PollActivity
		want     time.Duration
	}{
		{"playing_visible", playing, PollActivity{WindowVisible: true}, 90 * time.Millisecond},
		{"playing_hidden", playing, PollActivity{}, 90 * time.Millisecond},
		{"timer_visible", timerRunning, PollActivity{WindowVisible: true}, 150 * time.Millisecond},
		{"timer_hidden", timerRunning, PollActivity{}, 150 * time.Millisecond},
		{"idle_visible", idle, PollActivity{WindowVisible: true}, 5 * time.Second},
		{"idle_streaming", idle, PollActivity{StreamSubscribers: 1}, 5 * time.Second},
		{"idle_hidden", idle, PollActivity{}, 30 * time.Second},
		{"fullscreen_playing_hidden", fullscreenPlaying, PollActivity{}, 30 * time.Second},
		{"fullscreen_idle_hidden", fullscreenIdle, PollActivity{}, 30 * time.Second},
		{"fullscreen_idle_visible", fullscreenIdle, PollActivity{WindowVisible: true}, 5 * time.Second},
		{"fullscreen_idle_streaming", fullscreenIdle, PollActivity{StreamSubscribers: 2}, 5 * time.Second},
	}

	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			if got := pollInterval(tc.state, tc.activity); got != tc.want {
				t.Fatalf("pollInterval(%s) = %v, want %v", tc.name, got, tc.want)
			}
		})
	}
}

func TestActivityTrackerWakeTransitionsAndConcurrency(t *testing.T) {
	var wakes atomic.Int32
	tracker := &activityTracker{
		onWake: func() { wakes.Add(1) },
	}

	// Hidden -> visible triggers exactly one wake.
	tracker.setWindowVisible(true)
	if got := wakes.Load(); got != 1 {
		t.Fatalf("expected 1 wake on hidden->visible, got %d", got)
	}
	// Already active -> adding subscriber or re-setting visible must not spuriously wake.
	tracker.setWindowVisible(true)
	tracker.adjustStreamSubscribers(1)
	if got := wakes.Load(); got != 1 {
		t.Fatalf("expected no extra wake while already active, got %d", got)
	}
	// Dropping back to hidden idle must not wake.
	tracker.setWindowVisible(false)
	tracker.adjustStreamSubscribers(-1)
	if got := wakes.Load(); got != 1 {
		t.Fatalf("expected no wake on active->hidden, got %d", got)
	}
	// Hidden -> streaming triggers wake.
	tracker.adjustStreamSubscribers(1)
	if got := wakes.Load(); got != 2 {
		t.Fatalf("expected wake on hidden->streaming, got %d", got)
	}
	// Clamping negative subscriber count to zero.
	if rem := tracker.adjustStreamSubscribers(-5); rem != 0 {
		t.Fatalf("expected subscriber count clamped to 0, got %d", rem)
	}

	// Concurrent stress test under -race.
	var wg sync.WaitGroup
	for i := 0; i < 16; i++ {
		wg.Add(1)
		go func(id int) {
			defer wg.Done()
			for j := 0; j < 100; j++ {
				tracker.setWindowVisible((id+j)%2 == 0)
				tracker.adjustStreamSubscribers(1)
				_ = tracker.snapshot()
				tracker.adjustStreamSubscribers(-1)
				tracker.notify()
			}
		}(i)
	}
	wg.Wait()
	if got := tracker.snapshot().StreamSubscribers; got != 0 {
		t.Fatalf("expected balanced stream subscribers (0), got %d", got)
	}
}

func TestPollTrackerRespectsDynamicActivity(t *testing.T) {
	activity := PollActivity{}
	tracker := pollTracker{
		activityFn: func() PollActivity { return activity },
	}

	idleRaw := json.RawMessage(`{"success":true,"processId":100,"stateRevision":1}`)
	idleState := map[string]any{"success": true, "processId": float64(100), "stateRevision": float64(1)}
	unchangedRaw := json.RawMessage(`{"success":true,"unchanged":true,"stateRevision":1}`)
	unchangedState := map[string]any{"success": true, "unchanged": true, "stateRevision": float64(1)}

	calls := 0
	reqFn := func(string, any) (map[string]any, json.RawMessage, error) {
		calls++
		if calls == 1 {
			return idleState, idleRaw, nil
		}
		return unchangedState, unchangedRaw, nil
	}

	_, _, delay1, _, err := tracker.step(reqFn)
	if err != nil || delay1 != 30*time.Second {
		t.Fatalf("hidden idle step: delay=%v err=%v, want 30s", delay1, err)
	}

	activity.WindowVisible = true
	_, _, delay2, unchanged, err := tracker.step(reqFn)
	if err != nil || !unchanged || delay2 != 5*time.Second {
		t.Fatalf("visible idle unchanged step: delay=%v unchanged=%v err=%v, want 5s", delay2, unchanged, err)
	}

	activity.WindowVisible = false
	activity.StreamSubscribers = 1
	_, _, delay3, unchanged, err := tracker.step(reqFn)
	if err != nil || !unchanged || delay3 != 5*time.Second {
		t.Fatalf("streaming idle unchanged step: delay=%v unchanged=%v err=%v, want 5s", delay3, unchanged, err)
	}
}
