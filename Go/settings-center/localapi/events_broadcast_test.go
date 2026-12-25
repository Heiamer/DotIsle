package localapi

import (
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"golang.org/x/net/websocket"
)

type countingMarshaler struct {
	label string
	calls *atomic.Int64
}

func (m countingMarshaler) MarshalJSON() ([]byte, error) {
	m.calls.Add(1)
	return json.Marshal(m.label)
}

func TestPublishSerializesOnceAcrossMultipleWebSocketClients(t *testing.T) {
	const clientCount = 6

	srv := &Server{
		sockets: make(chan struct{}, clientCount+2),
		done:    make(chan struct{}),
		events:  snapshotStream{changed: make(chan struct{})},
	}
	defer close(srv.done)

	ts := httptest.NewServer(http.HandlerFunc(srv.stream))
	defer ts.Close()

	wsURL := "ws" + strings.TrimPrefix(ts.URL, "http")
	conns := make([]*websocket.Conn, clientCount)
	for i := range conns {
		conn, err := websocket.Dial(wsURL, "", ts.URL)
		if err != nil {
			t.Fatalf("dial client %d failed: %v", i, err)
		}
		conns[i] = conn
		defer conn.Close()
	}

	var marshalCalls atomic.Int64
	snap1 := map[string]any{
		"activeComponent": "music",
		"probe":           countingMarshaler{label: "v1", calls: &marshalCalls},
		"settings": map[string]any{
			"WeatherCity": "北京",
		},
	}
	srv.Publish(snap1)
	// Mutate caller map immediately after Publish to verify zero race / zero mutation.
	snap1["activeComponent"] = "mutated-after-publish"
	snap1["settings"].(map[string]any)["WeatherCity"] = "mutated"

	readAll := func(wantSeq uint64, wantProbe string) {
		t.Helper()
		frames := make([]string, clientCount)
		errCh := make(chan error, clientCount)
		var wg sync.WaitGroup
		for i, c := range conns {
			wg.Add(1)
			go func(idx int, conn *websocket.Conn) {
				defer wg.Done()
				_ = conn.SetReadDeadline(time.Now().Add(3 * time.Second))
				var msg string
				if err := websocket.Message.Receive(conn, &msg); err != nil {
					errCh <- fmt.Errorf("client %d receive failed: %w", idx, err)
					return
				}
				frames[idx] = msg
			}(i, c)
		}
		wg.Wait()
		close(errCh)
		for err := range errCh {
			t.Fatal(err)
		}
		for i := 1; i < clientCount; i++ {
			if frames[i] != frames[0] {
				t.Fatalf("client %d received different frame:\ngot:  %s\nwant: %s", i, frames[i], frames[0])
			}
		}
		var ev event
		if err := json.Unmarshal([]byte(frames[0]), &ev); err != nil {
			t.Fatalf("invalid JSON frame %q: %v", frames[0], err)
		}
		if ev.Type != "snapshot" || ev.Sequence != wantSeq || ev.State["probe"] != wantProbe {
			t.Fatalf("unexpected decoded event: %+v (raw=%s)", ev, frames[0])
		}
	}

	readAll(1, "v1")
	if got := marshalCalls.Load(); got != 1 {
		t.Fatalf("MarshalJSON calls after 1st Publish to %d clients = %d, want 1", clientCount, got)
	}

	srv.Publish(map[string]any{
		"activeComponent": "lyrics",
		"probe":           countingMarshaler{label: "v2", calls: &marshalCalls},
	})
	readAll(2, "v2")
	if got := marshalCalls.Load(); got != 2 {
		t.Fatalf("MarshalJSON calls after 2nd Publish to %d clients = %d, want 2", clientCount, got)
	}
}

func TestPublishEmptyAndInvalidSnapshots(t *testing.T) {
	srv := &Server{
		sockets: make(chan struct{}, 2),
		done:    make(chan struct{}),
		events:  snapshotStream{changed: make(chan struct{})},
	}
	defer close(srv.done)

	// Nil snapshot must be ignored.
	srv.Publish(nil)
	if srv.events.latest.sequence != 0 {
		t.Fatalf("nil Publish bumped sequence to %d", srv.events.latest.sequence)
	}

	// Empty non-nil map omits "state" key (matching omitempty on event.State).
	srv.Publish(map[string]any{})
	if srv.events.latest.sequence != 1 || srv.events.latest.payload != `{"type":"snapshot","sequence":1}` {
		t.Fatalf("unexpected empty snapshot payload: seq=%d payload=%s", srv.events.latest.sequence, srv.events.latest.payload)
	}

	// Unmarshalable payload must not bump sequence or overwrite previous valid payload.
	srv.Publish(map[string]any{"bad": make(chan int)})
	if srv.events.latest.sequence != 1 {
		t.Fatalf("invalid Publish bumped sequence to %d", srv.events.latest.sequence)
	}

	// Heartbeat payload matches legacy json.Marshal(event{Type:"heartbeat", Sequence:N}).
	hb := marshalHeartbeatPayload(42)
	wantHB, _ := json.Marshal(event{Type: "heartbeat", Sequence: 42})
	if hb != string(wantHB) {
		t.Fatalf("heartbeat payload = %s, want %s", hb, wantHB)
	}
}

func TestServerHasSubscribersAndObserverTransitions(t *testing.T) {
	srv := &Server{
		sockets: make(chan struct{}, 4),
		done:    make(chan struct{}),
		events:  snapshotStream{changed: make(chan struct{})},
	}
	defer close(srv.done)

	ts := httptest.NewServer(http.HandlerFunc(srv.stream))
	defer ts.Close()

	if srv.HasSubscribers() {
		t.Fatal("new server should not report active subscribers")
	}

	var mu sync.Mutex
	var transitions []bool
	transitionCh := make(chan bool, 8)
	srv.SetSubscriberObserver(func(has bool) {
		mu.Lock()
		transitions = append(transitions, has)
		mu.Unlock()
		transitionCh <- has
	})

	waitTransition := func(want bool) {
		t.Helper()
		select {
		case got := <-transitionCh:
			if got != want {
				t.Fatalf("subscriber transition = %v, want %v", got, want)
			}
		case <-time.After(3 * time.Second):
			t.Fatalf("timed out waiting for subscriber transition %v", want)
		}
	}

	// Registering observer immediately reports current state (false).
	waitTransition(false)

	wsURL := "ws" + strings.TrimPrefix(ts.URL, "http")
	c1, err := websocket.Dial(wsURL, "", ts.URL)
	if err != nil {
		t.Fatalf("dial client 1: %v", err)
	}
	waitTransition(true)
	if !srv.HasSubscribers() {
		t.Fatal("expected HasSubscribers() == true after 1st client connects")
	}

	// Connecting a 2nd client must not emit a duplicate true transition.
	c2, err := websocket.Dial(wsURL, "", ts.URL)
	if err != nil {
		_ = c1.Close()
		t.Fatalf("dial client 2: %v", err)
	}
	srv.Publish(map[string]any{"probe": "sync"})
	var msg string
	_ = c2.SetReadDeadline(time.Now().Add(2 * time.Second))
	if err := websocket.Message.Receive(c2, &msg); err != nil {
		_ = c1.Close()
		_ = c2.Close()
		t.Fatalf("client 2 receive: %v", err)
	}
	if !srv.HasSubscribers() {
		t.Fatal("expected HasSubscribers() == true with 2 clients")
	}

	// Closing 1st client keeps subscriber state true.
	_ = c1.Close()
	time.Sleep(50 * time.Millisecond)
	if !srv.HasSubscribers() {
		t.Fatal("expected HasSubscribers() == true while client 2 remains connected")
	}

	// Closing 2nd client transitions back to false.
	_ = c2.Close()
	waitTransition(false)
	if srv.HasSubscribers() {
		t.Fatal("expected HasSubscribers() == false after all clients disconnected")
	}

	mu.Lock()
	gotTransitions := append([]bool(nil), transitions...)
	mu.Unlock()
	if len(gotTransitions) != 3 || gotTransitions[0] != false || gotTransitions[1] != true || gotTransitions[2] != false {
		t.Fatalf("unexpected subscriber transitions: %v, want [false true false]", gotTransitions)
	}
}

func sampleSnapshotForBench() map[string]any {
	return map[string]any{
		"activeComponent": "music",
		"isPlaying":       true,
		"positionMs":      123456,
		"durationMs":      245000,
		"title":           "海阔天空 (Live)",
		"artist":          "Beyond",
		"settings": map[string]any{
			"WeatherCity":  "北京",
			"LocalFolders": []any{`C:\Music\A`, `C:\Music\B`, `D:\Lyrics\C`},
			"Motion":       map[string]any{"Duration": float64(480), "Spring": map[string]any{"Mass": float64(0.8)}},
		},
		"overviewWidgets": []any{
			map[string]any{"kind": "weather", "config": map[string]any{"city": "北京"}},
			map[string]any{"kind": "music", "config": map[string]any{"lyrics": true}},
		},
	}
}

// BenchmarkWebSocketFanOutBaselinePerClientMarshal simulates the pre-optimization
// path: CloneSnapshot on Publish + per-client json.Marshal & string conversion for 8 clients.
func BenchmarkWebSocketFanOutBaselinePerClientMarshal(b *testing.B) {
	const clients = 8
	snap := sampleSnapshotForBench()
	var sink int
	b.ReportAllocs()
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		cloned := CloneSnapshot(snap)
		ev := event{Type: "snapshot", Sequence: uint64(i + 1), State: cloned}
		for c := 0; c < clients; c++ {
			raw, err := json.Marshal(ev)
			if err != nil {
				b.Fatal(err)
			}
			s := string(raw)
			sink += len(s)
		}
	}
	_ = sink
}

// BenchmarkWebSocketFanOutSingleSerialization benchmarks the optimized path:
// single json.Marshal in Publish + sharing the immutable JSON string across 8 clients.
func BenchmarkWebSocketFanOutSingleSerialization(b *testing.B) {
	const clients = 8
	snap := sampleSnapshotForBench()
	srv := &Server{
		events: snapshotStream{changed: make(chan struct{})},
	}
	var sink int
	b.ReportAllocs()
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		srv.Publish(snap)
		srv.events.Lock()
		payload := srv.events.latest.payload
		srv.events.Unlock()
		for c := 0; c < clients; c++ {
			sink += len(payload)
		}
	}
	_ = sink
}
