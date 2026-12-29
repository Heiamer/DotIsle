package island

import (
	"bufio"
	"encoding/json"
	"errors"
	"fmt"
	"net"
	"sync"
	"sync/atomic"
	"testing"
	"time"
)

type fakePipeServer struct {
	mu          sync.Mutex
	handler     func(req map[string]any, connReqIdx int) (resp []byte, closeAfter bool, dropBeforeResp bool)
	dialErrLeft int
	dials       atomic.Int64
	requests    atomic.Int64
}

func (s *fakePipeServer) dial() (PipeConn, error) {
	s.mu.Lock()
	if s.dialErrLeft > 0 {
		s.dialErrLeft--
		s.mu.Unlock()
		return nil, errors.New("simulated transient pipe busy")
	}
	s.mu.Unlock()

	s.dials.Add(1)
	clientConn, serverConn := net.Pipe()
	go s.serve(serverConn)
	return clientConn, nil
}

func (s *fakePipeServer) serve(conn net.Conn) {
	defer conn.Close()
	r := bufio.NewReader(conn)
	reqIdx := 0
	for {
		line, err := r.ReadBytes('\n')
		if err != nil {
			return
		}
		reqIdx++
		s.requests.Add(1)
		var req map[string]any
		if err := json.Unmarshal(line, &req); err != nil {
			return
		}
		s.mu.Lock()
		h := s.handler
		s.mu.Unlock()
		resp, closeAfter, dropBefore := h(req, reqIdx)
		if dropBefore {
			return
		}
		if _, err := conn.Write(resp); err != nil {
			return
		}
		if closeAfter {
			return
		}
	}
}

func TestPersistentClientReusesSingleConnection(t *testing.T) {
	srv := &fakePipeServer{
		handler: func(req map[string]any, connReqIdx int) ([]byte, bool, bool) {
			return []byte(fmt.Sprintf(`{"ok":true,"seq":%d,"renderFrames":%d}`+"\n", connReqIdx, connReqIdx*10)), false, false
		},
	}
	client := NewPersistentClient(PersistentClientConfig{
		Dial:       srv.dial,
		RetryDelay: 5 * time.Millisecond,
		MaxBackoff: 20 * time.Millisecond,
	})
	defer client.Close()

	for i := 1; i <= 10; i++ {
		resp, err := client.Do("state", nil)
		if err != nil {
			t.Fatalf("call %d failed: %v", i, err)
		}
		if resp.Map["seq"] != float64(i) {
			t.Fatalf("call %d seq=%v want %d", i, resp.Map["seq"], i)
		}
		if len(resp.RawJSON) == 0 {
			t.Fatalf("call %d missing RawJSON", i)
		}
	}
	st := client.Stats()
	if st.DialCount != 1 {
		t.Fatalf("expected single persistent dial, got DialCount=%d", st.DialCount)
	}
	if st.ReuseCount != 9 {
		t.Fatalf("expected 9 reuses, got ReuseCount=%d", st.ReuseCount)
	}
}

func TestPersistentClientFastReconnectAfterServerDisconnect(t *testing.T) {
	var totalServed atomic.Int64
	srv := &fakePipeServer{
		handler: func(req map[string]any, connReqIdx int) ([]byte, bool, bool) {
			n := totalServed.Add(1)
			// Close connection after first response to simulate server idle keep-alive disconnect.
			return []byte(fmt.Sprintf(`{"ok":true,"served":%d}`+"\n", n)), connReqIdx == 1, false
		},
	}
	client := NewPersistentClient(PersistentClientConfig{
		Dial:       srv.dial,
		RetryDelay: 5 * time.Millisecond,
		MaxBackoff: 20 * time.Millisecond,
	})
	defer client.Close()

	for i := 1; i <= 4; i++ {
		resp, err := client.Do("state", nil)
		if err != nil {
			t.Fatalf("call %d failed: %v", i, err)
		}
		if resp.Map["ok"] != true {
			t.Fatalf("call %d unexpected reply: %v", i, resp.Map)
		}
	}
	st := client.Stats()
	if st.DialCount < 2 {
		t.Fatalf("expected reconnect dials >= 2, got %+v", st)
	}
	if st.ReconnectCount < 1 {
		t.Fatalf("expected ReconnectCount >= 1, got %+v", st)
	}
}

func TestPersistentClientCoalescesConcurrentStateRequests(t *testing.T) {
	gate := make(chan struct{})
	entered := make(chan struct{}, 1)
	srv := &fakePipeServer{
		handler: func(req map[string]any, connReqIdx int) ([]byte, bool, bool) {
			select {
			case entered <- struct{}{}:
			default:
			}
			<-gate
			return []byte(`{"ok":true,"title":"SongA","renderFrames":42}` + "\n"), false, false
		},
	}
	client := NewPersistentClient(PersistentClientConfig{
		Dial:       srv.dial,
		RetryDelay: 5 * time.Millisecond,
		MaxBackoff: 20 * time.Millisecond,
	})
	defer client.Close()

	const workers = 12
	var wg sync.WaitGroup
	errs := make(chan error, workers)

	// Start first caller and wait until it is in-flight on the pipe.
	wg.Add(1)
	go func() {
		defer wg.Done()
		resp, err := client.Do("state", nil)
		if err != nil {
			errs <- err
			return
		}
		if resp.Map["title"] != "SongA" {
			errs <- fmt.Errorf("unexpected title %v", resp.Map["title"])
		}
	}()
	<-entered

	// Launch 11 concurrent "state" callers while the first is in-flight.
	for i := 1; i < workers; i++ {
		wg.Add(1)
		go func(id int) {
			defer wg.Done()
			resp, err := client.Do("state", nil)
			if err != nil {
				errs <- err
				return
			}
			// Mutate our own decoded map to prove no data race under -race.
			resp.Map["localMut"] = id
			if resp.Map["title"] != "SongA" {
				errs <- fmt.Errorf("unexpected title %v", resp.Map["title"])
			}
		}(i)
	}
	// Give waiters time to join the singleflight group before releasing server.
	time.Sleep(25 * time.Millisecond)
	close(gate)
	wg.Wait()
	close(errs)
	for err := range errs {
		t.Fatal(err)
	}

	if got := srv.requests.Load(); got != 1 {
		t.Fatalf("expected 1 coalesced server round-trip, got %d", got)
	}
	if st := client.Stats(); st.CoalescedRequests != workers-1 {
		t.Fatalf("expected %d coalesced requests, got %d", workers-1, st.CoalescedRequests)
	}
}

func TestPersistentClientNeverReplaysDeliveredMutation(t *testing.T) {
	srv := &fakePipeServer{
		handler: func(req map[string]any, connReqIdx int) ([]byte, bool, bool) {
			// Drop connection AFTER reading the mutation request (delivered=true).
			return nil, true, true
		},
	}
	client := NewPersistentClient(PersistentClientConfig{
		Dial:       srv.dial,
		RetryDelay: 5 * time.Millisecond,
		MaxBackoff: 20 * time.Millisecond,
	})
	defer client.Close()

	_, err := client.Do("update", map[string]any{"theme": "dark"})
	if err == nil {
		t.Fatal("expected error when server dropped after receiving mutation")
	}
	if got := srv.requests.Load(); got != 1 {
		t.Fatalf("mutation must NOT be replayed after delivery; server saw %d requests", got)
	}
}

func TestPersistentClientDialBackoffRecovers(t *testing.T) {
	srv := &fakePipeServer{
		dialErrLeft: 2,
		handler: func(req map[string]any, connReqIdx int) ([]byte, bool, bool) {
			return []byte(`{"ok":true}` + "\n"), false, false
		},
	}
	client := NewPersistentClient(PersistentClientConfig{
		Dial:       srv.dial,
		RetryDelay: 5 * time.Millisecond,
		MaxBackoff: 25 * time.Millisecond,
	})
	defer client.Close()

	resp, err := client.Do("state", nil)
	if err != nil {
		t.Fatalf("expected recovery after transient dial errors, got %v", err)
	}
	if resp.Map["ok"] != true {
		t.Fatalf("unexpected reply: %v", resp.Map)
	}
}

func TestSameSnapshotRawIgnoresRenderFrames(t *testing.T) {
	a := []byte(`{"version":"5.6.4","isPlaying":true,"title":"Hello","renderFrames":101}`)
	b := []byte(`{"version":"5.6.4","isPlaying":true,"title":"Hello","renderFrames":20999}`)
	c := []byte(`{"version":"5.6.4","isPlaying":false,"title":"Hello","renderFrames":20999}`)
	midA := []byte(`{"renderFrames":1,"version":"5.6.4","isPlaying":true}`)
	midB := []byte(`{"renderFrames":999,"version":"5.6.4","isPlaying":true}`)

	if same, ok := SameSnapshotRaw(a, b); !ok || !same {
		t.Fatalf("expected equal ignoring trailing renderFrames, got same=%v ok=%v", same, ok)
	}
	if same, ok := SameSnapshotRaw(a, c); !ok || same {
		t.Fatalf("expected different when isPlaying changed, got same=%v ok=%v", same, ok)
	}
	if same, ok := SameSnapshotRaw(midA, midB); !ok || !same {
		t.Fatalf("expected equal ignoring leading renderFrames, got same=%v ok=%v", same, ok)
	}
	if same, ok := SameSnapshotRaw(nil, a); ok || same {
		t.Fatalf("expected ok=false for nil prevRaw, got same=%v ok=%v", same, ok)
	}
}

func TestReusedConnectionNeverReplaysMutationOnReplyEOF(t *testing.T) {
	var mutations atomic.Int64
	srv := &fakePipeServer{handler: func(req map[string]any, _ int) ([]byte, bool, bool) {
		if req["command"] == "state" {
			return []byte("{}\n"), false, false
		}
		mutations.Add(1)
		return nil, true, true // command applied, but reply lost
	}}
	client := NewPersistentClient(PersistentClientConfig{Dial: srv.dial, RetryDelay: time.Millisecond})
	defer client.Close()
	if _, err := client.Do("state", nil); err != nil {
		t.Fatal(err)
	}
	if _, err := client.Do("toggle", nil); err == nil {
		t.Fatal("expected lost reply")
	}
	if got := mutations.Load(); got != 1 {
		t.Fatalf("applied %d times, want exactly once", got)
	}
}

func TestBusyClientReleasesSingleInstancePipe(t *testing.T) {
	srv := &fakePipeServer{handler: func(map[string]any, int) ([]byte, bool, bool) {
		return []byte("{}\n"), false, false
	}}
	client := NewPersistentClient(PersistentClientConfig{Dial: srv.dial})
	defer client.Close()
	for i := 0; i < 13; i++ {
		if _, err := client.Do("state", nil); err != nil {
			t.Fatal(err)
		}
	}
	if got := srv.dials.Load(); got != 2 {
		t.Fatalf("got %d dials; expected a yield after 12 replies", got)
	}
}

func TestPersistentClientIdleTTLZeroReconnectUnderPolling(t *testing.T) {
	now := time.Date(2026, 12, 28, 12, 0, 0, 0, time.UTC)
	var clockMu sync.Mutex
	advance := func(d time.Duration) {
		clockMu.Lock()
		now = now.Add(d)
		clockMu.Unlock()
	}
	nowFn := func() time.Time {
		clockMu.Lock()
		defer clockMu.Unlock()
		return now
	}

	srv := &fakePipeServer{handler: func(req map[string]any, _ int) ([]byte, bool, bool) {
		if req["command"] == "close" {
			return []byte(`{"success":true,"closed":true}` + "\n"), true, false
		}
		return []byte(`{"success":true}` + "\n"), false, false
	}}
	client := NewPersistentClient(PersistentClientConfig{
		Dial:       srv.dial,
		Now:        nowFn,
		RetryDelay: time.Millisecond,
	})
	defer client.Close()

	// Foreground 600ms polling (5 ticks) and background 2s polling (4 ticks) stay
	// well below DefaultIdleTTL (3500ms) and reuse the same connection with zero reconnects.
	for i := 0; i < 5; i++ {
		if _, err := client.Do("state", nil); err != nil {
			t.Fatalf("foreground poll %d failed: %v", i, err)
		}
		advance(600 * time.Millisecond)
	}
	for i := 0; i < 4; i++ {
		if _, err := client.Do("state", nil); err != nil {
			t.Fatalf("background poll %d failed: %v", i, err)
		}
		advance(2 * time.Second)
	}

	st := client.Stats()
	if st.DialCount != 1 {
		t.Fatalf("expected 1 dial across 600ms/2s polling, got %+v", st)
	}
	if st.ReconnectCount != 0 {
		t.Fatalf("expected 0 reconnects, got %+v", st)
	}
	if st.IdleRotations != 0 {
		t.Fatalf("expected 0 idle rotations, got %+v", st)
	}
}

func TestPersistentClientIdleTTLRotatesGracefullyBeforeWrite(t *testing.T) {
	now := time.Date(2026, 12, 28, 12, 0, 0, 0, time.UTC)
	var closeFrames atomic.Int64
	var writeAttempts atomic.Int64
	srv := &fakePipeServer{handler: func(req map[string]any, _ int) ([]byte, bool, bool) {
		if req["command"] == "close" {
			closeFrames.Add(1)
			return []byte(`{"success":true,"closed":true}` + "\n"), true, false
		}
		if req["command"] == "update" {
			writeAttempts.Add(1)
		}
		return []byte(`{"success":true}` + "\n"), false, false
	}}
	client := NewPersistentClient(PersistentClientConfig{
		Dial:       srv.dial,
		IdleTTL:    DefaultIdleTTL,
		Now:        func() time.Time { return now },
		RetryDelay: time.Millisecond,
	})
	defer client.Close()

	if _, err := client.Do("state", nil); err != nil {
		t.Fatalf("initial state failed: %v", err)
	}
	// Advance past DefaultIdleTTL (3500ms) but before ServerKeepAliveIdle (5000ms).
	now = now.Add(3600 * time.Millisecond)

	resp, err := client.Do("update", map[string]any{"key": "IslandTopGap", "value": 12})
	if err != nil {
		t.Fatalf("write after idle TTL rotation failed: %v", err)
	}
	if resp.Map["success"] != true {
		t.Fatalf("unexpected write reply: %v", resp.Map)
	}
	st := client.Stats()
	if st.IdleRotations != 1 || st.DialCount != 2 || st.ReconnectCount != 0 {
		t.Fatalf("unexpected stats after proactive idle rotation: %+v", st)
	}
	if closeFrames.Load() != 1 {
		t.Fatalf("expected 1 graceful close handshake frame, got %d", closeFrames.Load())
	}
	if writeAttempts.Load() != 1 {
		t.Fatalf("expected write delivered exactly once, got %d", writeAttempts.Load())
	}
}

func TestPersistentClientClampsIdleTTLBelowServerKeepAlive(t *testing.T) {
	client := NewPersistentClient(PersistentClientConfig{
		IdleTTL: 10 * time.Second,
	})
	if client.cfg.IdleTTL >= ServerKeepAliveIdle {
		t.Fatalf("IdleTTL %v must stay strictly below ServerKeepAliveIdle %v", client.cfg.IdleTTL, ServerKeepAliveIdle)
	}
	if client.cfg.IdleTTL != DefaultIdleTTL {
		t.Fatalf("oversized IdleTTL should fall back to DefaultIdleTTL (%v), got %v", DefaultIdleTTL, client.cfg.IdleTTL)
	}
}
