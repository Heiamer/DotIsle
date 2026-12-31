package island

import (
	"bufio"
	"encoding/json"
	"errors"
	"fmt"
	"io"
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

// singleInstancePipeServer simulates a strict nMaxInstances=1 Named Pipe server
// with keep-alive idle timeout (e.g. 5s) and graceful "close" frame handling.
type singleInstancePipeServer struct {
	slot          chan struct{}
	keepAliveIdle time.Duration
	dials         atomic.Int64
	requests      atomic.Int64
	closeFrames   atomic.Int64
}

func newSingleInstancePipeServer(keepAliveIdle time.Duration) *singleInstancePipeServer {
	s := &singleInstancePipeServer{
		slot:          make(chan struct{}, 1),
		keepAliveIdle: keepAliveIdle,
	}
	s.slot <- struct{}{}
	return s
}

func (s *singleInstancePipeServer) dialWithTimeout(timeout time.Duration) (PipeConn, error) {
	timer := time.NewTimer(timeout)
	defer timer.Stop()
	select {
	case <-s.slot:
	case <-timer.C:
		return nil, errors.New("connect timeout: single-instance pipe busy")
	}
	s.dials.Add(1)
	clientConn, serverConn := net.Pipe()
	go s.serve(serverConn)
	return clientConn, nil
}

func (s *singleInstancePipeServer) serve(conn net.Conn) {
	defer func() {
		_ = conn.Close()
		s.slot <- struct{}{}
	}()
	r := bufio.NewReader(conn)
	for {
		if s.keepAliveIdle > 0 {
			_ = conn.SetReadDeadline(time.Now().Add(s.keepAliveIdle))
		}
		line, err := r.ReadBytes('\n')
		if err != nil {
			return
		}
		s.requests.Add(1)
		var req map[string]any
		if err := json.Unmarshal(line, &req); err != nil {
			return
		}
		if req["command"] == "close" {
			s.closeFrames.Add(1)
			_, _ = conn.Write([]byte(`{"success":true,"closed":true}` + "\n"))
			return
		}
		if _, err := conn.Write([]byte(`{"success":true}` + "\n")); err != nil {
			return
		}
	}
}

func TestPersistentClientIdleReleasePreventsSingleInstanceStarvation(t *testing.T) {
	srv := newSingleInstancePipeServer(5 * time.Second)

	// Production-aligned IdleRelease (350ms) and MaxConnAge (1500ms).
	client1 := NewPersistentClient(PersistentClientConfig{
		Dial:        func() (PipeConn, error) { return srv.dialWithTimeout(600 * time.Millisecond) },
		RetryDelay:  5 * time.Millisecond,
		MaxBackoff:  20 * time.Millisecond,
		IdleRelease: 350 * time.Millisecond,
		MaxConnAge:  1500 * time.Millisecond,
	})
	defer client1.Close()

	// Scenario 1: client1 performs a request and then goes idle (e.g. hidden 2s/5s poll).
	if _, err := client1.Do("state", nil); err != nil {
		t.Fatalf("client1 initial state failed: %v", err)
	}

	// Client2 (simulating external E2E/CLI caller) must acquire the single-instance
	// pipe well under 600ms because client1's IdleRelease proactively sends "close".
	client2 := NewPersistentClient(PersistentClientConfig{
		Dial:        func() (PipeConn, error) { return srv.dialWithTimeout(550 * time.Millisecond) },
		RetryDelay:  5 * time.Millisecond,
		MaxBackoff:  20 * time.Millisecond,
		IdleRelease: 100 * time.Millisecond,
	})
	defer client2.Close()

	start := time.Now()
	if _, err := client2.Do("state", nil); err != nil {
		t.Fatalf("client2 starved against idle client1: %v", err)
	}
	elapsed := time.Since(start)
	if elapsed >= 600*time.Millisecond {
		t.Fatalf("client2 took %v (>= 600ms) to acquire pipe", elapsed)
	}
	client2.Close()

	if got := srv.closeFrames.Load(); got < 1 {
		t.Fatalf("expected >= 1 graceful close frame from IdleRelease, got %d", got)
	}
	if st := client1.Stats(); st.IdleReleases < 1 {
		t.Fatalf("expected client1 IdleReleases >= 1, got %+v", st)
	}

	// Scenario 2: client1 polls at 500ms cadence; client2 contends concurrently
	// and must still connect and succeed in < 600ms.
	stopPoll := make(chan struct{})
	pollDone := make(chan struct{})
	go func() {
		defer close(pollDone)
		ticker := time.NewTicker(500 * time.Millisecond)
		defer ticker.Stop()
		for {
			select {
			case <-stopPoll:
				return
			case <-ticker.C:
				_, _ = client1.Do("state", nil)
			}
		}
	}()

	time.Sleep(50 * time.Millisecond)
	start2 := time.Now()
	if _, err := client2.Do("state", nil); err != nil {
		close(stopPoll)
		<-pollDone
		t.Fatalf("client2 starved during 500ms polling: %v", err)
	}
	if elapsed2 := time.Since(start2); elapsed2 >= 600*time.Millisecond {
		close(stopPoll)
		<-pollDone
		t.Fatalf("client2 took %v (>= 600ms) during 500ms polling", elapsed2)
	}
	close(stopPoll)
	<-pollDone
}

func TestPersistentClientMaxConnAgeYieldsSingleInstancePipe(t *testing.T) {
	srv := newSingleInstancePipeServer(5 * time.Second)

	// Client1 polls every 40ms with IdleRelease disabled, relying on MaxConnAge (200ms)
	// to yield the single-instance pipe before starving other callers.
	client1 := NewPersistentClient(PersistentClientConfig{
		Dial:       func() (PipeConn, error) { return srv.dialWithTimeout(600 * time.Millisecond) },
		RetryDelay: 5 * time.Millisecond,
		MaxBackoff: 20 * time.Millisecond,
		MaxConnAge: 200 * time.Millisecond,
	})
	defer client1.Close()

	if _, err := client1.Do("state", nil); err != nil {
		t.Fatalf("client1 initial state failed: %v", err)
	}

	stopPoll := make(chan struct{})
	pollDone := make(chan struct{})
	go func() {
		defer close(pollDone)
		ticker := time.NewTicker(40 * time.Millisecond)
		defer ticker.Stop()
		for {
			select {
			case <-stopPoll:
				return
			case <-ticker.C:
				_, _ = client1.Do("state", nil)
			}
		}
	}()

	// External client2 tries to acquire the single-instance pipe while client1
	// is continuously polling at 40ms.
	start := time.Now()
	conn2, err := srv.dialWithTimeout(550 * time.Millisecond)
	elapsed := time.Since(start)
	close(stopPoll)
	if err != nil {
		<-pollDone
		t.Fatalf("client2 starved despite MaxConnAge=200ms: %v", err)
	}
	_ = conn2.Close()
	<-pollDone

	if elapsed >= 600*time.Millisecond {
		t.Fatalf("client2 waited %v (>= 600ms) for MaxConnAge yield", elapsed)
	}
	if st := client1.Stats(); st.MaxAgeRotations < 1 {
		t.Fatalf("expected MaxAgeRotations >= 1, got %+v", st)
	}
	if got := srv.closeFrames.Load(); got < 1 {
		t.Fatalf("expected >= 1 graceful close frame on MaxConnAge yield, got %d", got)
	}
}

func TestPersistentClientConcurrentDoIdleReleaseAndCloseRace(t *testing.T) {
	srv := &fakePipeServer{handler: func(req map[string]any, _ int) ([]byte, bool, bool) {
		if req["command"] == "close" {
			return []byte(`{"success":true,"closed":true}` + "\n"), true, false
		}
		return []byte(`{"success":true}` + "\n"), false, false
	}}
	client := NewPersistentClient(PersistentClientConfig{
		Dial:        srv.dial,
		RetryDelay:  time.Millisecond,
		MaxBackoff:  5 * time.Millisecond,
		IdleRelease: 5 * time.Millisecond,
		MaxConnAge:  15 * time.Millisecond,
	})

	stop := make(chan struct{})
	var wg sync.WaitGroup

	// Concurrent state & mutation callers.
	for i := 0; i < 6; i++ {
		wg.Add(1)
		go func(id int) {
			defer wg.Done()
			for {
				select {
				case <-stop:
					return
				default:
					if id%2 == 0 {
						_, _ = client.Do("state", nil)
					} else {
						_, _ = client.Do("update", map[string]any{"worker": id})
					}
					time.Sleep(2 * time.Millisecond)
				}
			}
		}(i)
	}

	// Concurrent explicit Close() callers racing with IdleRelease timers and Do().
	for i := 0; i < 2; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			for {
				select {
				case <-stop:
					return
				default:
					client.Close()
					time.Sleep(4 * time.Millisecond)
				}
			}
		}()
	}

	time.Sleep(150 * time.Millisecond)
	close(stop)
	wg.Wait()
	client.Close()
	// Allow any in-flight AfterFunc callback to observe closed state cleanly.
	time.Sleep(20 * time.Millisecond)
}

func TestPersistentClientStateCoalescedPanicRecoveryUnblocksWaiters(t *testing.T) {
	dialStarted := make(chan struct{})
	releasePanic := make(chan struct{})
	var dialCalls atomic.Int32

	client := NewPersistentClient(PersistentClientConfig{
		Dial: func() (PipeConn, error) {
			n := dialCalls.Add(1)
			if n == 1 {
				close(dialStarted)
				<-releasePanic
				panic("simulated dial panic")
			}
			cConn, sConn := net.Pipe()
			go func() {
				defer sConn.Close()
				r := bufio.NewReader(sConn)
				if _, err := r.ReadBytes('\n'); err != nil {
					return
				}
				_, _ = sConn.Write([]byte(`{"success":true,"recovered":true}` + "\n"))
			}()
			return cConn, nil
		},
		RetryDelay: 5 * time.Millisecond,
		MaxBackoff: 10 * time.Millisecond,
	})
	defer client.Close()

	leaderPanicked := make(chan any, 1)
	go func() {
		defer func() {
			leaderPanicked <- recover()
		}()
		_, _ = client.Do("state", nil)
	}()

	<-dialStarted

	const waiters = 4
	waiterErrs := make(chan error, waiters)
	for i := 0; i < waiters; i++ {
		go func() {
			_, err := client.Do("state", nil)
			waiterErrs <- err
		}()
	}

	// Ensure waiters have joined the coalesced inflightState call.
	deadline := time.Now().Add(500 * time.Millisecond)
	for time.Now().Before(deadline) {
		if client.Stats().CoalescedRequests >= waiters {
			break
		}
		time.Sleep(2 * time.Millisecond)
	}

	close(releasePanic)

	select {
	case r := <-leaderPanicked:
		if r == nil {
			t.Fatal("expected leader panic to propagate to leader caller")
		}
	case <-time.After(2 * time.Second):
		t.Fatal("leader goroutine did not exit after panic")
	}

	for i := 0; i < waiters; i++ {
		select {
		case err := <-waiterErrs:
			if err == nil {
				t.Fatal("waiter must receive a real error when leader panics, not a forged success")
			}
		case <-time.After(2 * time.Second):
			t.Fatal("coalesced waiter deadlocked after leader panic")
		}
	}

	// Subsequent state request must recover cleanly without hanging.
	resp, err := client.Do("state", nil)
	if err != nil {
		t.Fatalf("subsequent state request after panic recovery failed: %v", err)
	}
	if ok, _ := resp.Map["recovered"].(bool); !ok {
		t.Fatalf("unexpected recovery response: %#v", resp.Map)
	}
}

func TestPersistentClientBoundedResponseLineLimits(t *testing.T) {
	// 1) Pure unit tests of readBoundedLine boundaries.
	exactLine := []byte(`{"ok":true}` + "\n") // 12 bytes
	got, err := readBoundedLine(bufio.NewReaderSize(newSliceReader(exactLine), 16), len(exactLine))
	if err != nil || string(got) != string(exactLine) {
		t.Fatalf("exact boundary failed: got=%q err=%v", got, err)
	}

	overByOne := []byte(`{"ok":true}x` + "\n") // 13 bytes > 12
	if _, err := readBoundedLine(bufio.NewReaderSize(newSliceReader(overByOne), 16), len(exactLine)); !errors.Is(err, ErrResponseTooLarge) {
		t.Fatalf("expected ErrResponseTooLarge for max+1, got %v", err)
	}

	noNewline := make([]byte, 256)
	for i := range noNewline {
		noNewline[i] = 'a'
	}
	if _, err := readBoundedLine(bufio.NewReaderSize(newSliceReader(noNewline), 16), 64); !errors.Is(err, ErrResponseTooLarge) {
		t.Fatalf("expected ErrResponseTooLarge for no-newline stream, got %v", err)
	}

	// 2) PersistentClient roundTrip enforces MaxResponseBytes and closes polluted conn.
	const limit = 128
	var connCount atomic.Int32
	client := NewPersistentClient(PersistentClientConfig{
		MaxResponseBytes: limit,
		ReaderBufferSize: 32,
		RetryDelay:       5 * time.Millisecond,
		MaxBackoff:       10 * time.Millisecond,
		Dial: func() (PipeConn, error) {
			n := connCount.Add(1)
			cConn, sConn := net.Pipe()
			go func() {
				defer sConn.Close()
				r := bufio.NewReader(sConn)
				if _, err := r.ReadBytes('\n'); err != nil {
					return
				}
				if n == 1 {
					// Send oversized payload (> limit) without newline.
					big := make([]byte, limit+64)
					for i := range big {
						big[i] = 'x'
					}
					_, _ = sConn.Write(big)
					return
				}
				_, _ = sConn.Write([]byte(`{"success":true}` + "\n"))
			}()
			return cConn, nil
		},
	})
	defer client.Close()

	// Mutation command does not retry after write delivery; must fail with ErrResponseTooLarge and drop conn.
	if _, err := client.Do("update", map[string]any{"k": "v"}); !errors.Is(err, ErrResponseTooLarge) {
		t.Fatalf("expected ErrResponseTooLarge from roundTrip, got %v", err)
	}
	// Next call must dial a fresh connection and succeed.
	if _, err := client.Do("update", map[string]any{"k": "v2"}); err != nil {
		t.Fatalf("follow-up request on fresh connection failed: %v", err)
	}

	// 3) gracefulCloseConnLocked caps oversized close reply (> 4 KiB) without OOM or hang.
	client2 := NewPersistentClient(PersistentClientConfig{
		ReaderBufferSize: 64,
		Dial: func() (PipeConn, error) {
			cConn, sConn := net.Pipe()
			go func() {
				defer sConn.Close()
				r := bufio.NewReader(sConn)
				for {
					line, err := r.ReadBytes('\n')
					if err != nil {
						return
					}
					var req map[string]any
					_ = json.Unmarshal(line, &req)
					if req["command"] == "close" {
						oversized := make([]byte, gracefulCloseMaxResponseBytes+512)
						for i := range oversized {
							oversized[i] = 'z'
						}
						_, _ = sConn.Write(oversized)
						return
					}
					_, _ = sConn.Write([]byte(`{"success":true}` + "\n"))
				}
			}()
			return cConn, nil
		},
	})
	if _, err := client2.Do("state", nil); err != nil {
		t.Fatalf("initial state failed: %v", err)
	}
	done := make(chan struct{})
	go func() {
		client2.Close()
		close(done)
	}()
	select {
	case <-done:
	case <-time.After(2 * time.Second):
		t.Fatal("Close() hung on oversized graceful close response")
	}
}

type sliceReader struct {
	data []byte
	pos  int
}

func newSliceReader(b []byte) *sliceReader { return &sliceReader{data: b} }

func (s *sliceReader) Read(p []byte) (int, error) {
	if s.pos >= len(s.data) {
		return 0, io.EOF
	}
	n := copy(p, s.data[s.pos:])
	s.pos += n
	return n, nil
}
