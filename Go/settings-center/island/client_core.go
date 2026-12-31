package island

import (
	"bufio"
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"io"
	"reflect"
	"sync"
	"time"
)

// PipeConn abstracts an overlapped named-pipe (or in-memory test) connection so
// persistent connection reuse, reconnect backoff, and in-flight deduplication
// can be tested on both Linux (-race) and Windows.
type PipeConn interface {
	io.ReadWriteCloser
	SetDeadline(t time.Time) error
}

// Response carries both the decoded JSON map and the original trimmed JSON line
// bytes from the native island server, avoiding redundant deep-copy + re-marshal.
type Response struct {
	Map     map[string]any
	RawJSON []byte
}

const (
	// ServerKeepAliveIdle mirrors C++ pipe_framing::kKeepAliveIdleMs (5000ms).
	ServerKeepAliveIdle = 5000 * time.Millisecond
	// DefaultIdleTTL proactively recycles idle client connections strictly
	// before the native server closes them, keeping a >= 1500ms safety margin.
	DefaultIdleTTL = 3500 * time.Millisecond
	// gracefulCloseTimeout bounds the best-effort close handshake frame.
	gracefulCloseTimeout = 150 * time.Millisecond
)

var gracefulCloseFrame = []byte(`{"version":1,"command":"close","value":null}` + "\n")

// PersistentClientConfig tunes connection reuse, reconnect backoff, and timeouts.
type PersistentClientConfig struct {
	// Dial opens a new connection to the target pipe (may block up to its own deadline).
	Dial func() (PipeConn, error)
	// DialContext optionally opens a new connection honoring ctx cancellation.
	DialContext func(context.Context) (PipeConn, error)
	// PipeKey optionally identifies the current target pipe name (e.g. from env);
	// when the key changes, any cached connection is closed before dialing.
	PipeKey func() string
	// ReadTimeout bounds one write+read round trip on the pipe.
	ReadTimeout func() time.Duration
	// RetryDelay is the base delay between retries (exponentially backed off on
	// consecutive dial failures). Defaults to 120ms when <= 0.
	RetryDelay time.Duration
	// MaxBackoff caps exponential dial backoff. Defaults to 500ms when <= 0.
	MaxBackoff time.Duration
	// IdleTTL is the maximum idle duration a cached connection may be reused
	// before the client proactively performs a graceful close and redials.
	// Defaults to DefaultIdleTTL (3500ms) and is always strictly clamped below
	// ServerKeepAliveIdle (5000ms).
	IdleTTL time.Duration
	// IdleRelease optionally schedules a proactive graceful close after the
	// cached connection has been idle for this duration. When <= 0, proactive
	// idle release is disabled (preserving lazy IdleTTL rotation behavior).
	IdleRelease time.Duration
	// MaxConnAge optionally bounds how long a single cached connection may be
	// held across repeated requests before the client proactively performs a
	// graceful close to yield the pipe. When <= 0, age-based yielding is disabled.
	MaxConnAge time.Duration
	// Now provides the clock for idle TTL checks (defaults to time.Now).
	Now func() time.Time
	// ReaderBufferSize sets the bufio.Reader buffer size (default 64 KiB).
	ReaderBufferSize int
}

type inflightStateCall struct {
	done chan struct{}
	resp Response
	err  error
}

// PersistentClient reuses a single PipeConn and bufio.Reader across requests,
// performs fast reconnect on stale/broken pipes with exponential dial backoff,
// and deduplicates concurrent read-only "state" requests in-flight.
type PersistentClient struct {
	requestsOnConn int // protected by connMu
	cfg            PersistentClientConfig

	// connMu serializes actual pipe I/O and protects conn/reader/backoff state.
	connMu          sync.Mutex
	conn            PipeConn
	reader          *bufio.Reader
	connKey         string
	connOpenedAt    time.Time
	lastActiveAt    time.Time
	idleTimer       *time.Timer
	activitySeq     uint64
	consecutiveFail int

	// inflightMu coordinates singleflight coalescing for concurrent "state" calls.
	inflightMu    sync.Mutex
	inflightState *inflightStateCall

	// statsMu protects counters inspected by unit tests.
	statsMu sync.Mutex
	stats   ClientStats
}

// ClientStats exposes connection reuse and deduplication counters for tests.
type ClientStats struct {
	DialCount         int64
	ReuseCount        int64
	ReconnectCount    int64
	IdleRotations     int64
	IdleReleases      int64
	MaxAgeRotations   int64
	GracefulCloses    int64
	CoalescedRequests int64
}

// NewPersistentClient constructs a PersistentClient with safe defaults.
func NewPersistentClient(cfg PersistentClientConfig) *PersistentClient {
	if cfg.RetryDelay <= 0 {
		cfg.RetryDelay = 120 * time.Millisecond
	}
	if cfg.MaxBackoff <= 0 {
		cfg.MaxBackoff = 500 * time.Millisecond
	}
	if cfg.IdleTTL <= 0 || cfg.IdleTTL >= ServerKeepAliveIdle {
		cfg.IdleTTL = DefaultIdleTTL
	}
	if cfg.Now == nil {
		cfg.Now = time.Now
	}
	if cfg.ReaderBufferSize <= 0 {
		cfg.ReaderBufferSize = 1 << 16
	}
	return &PersistentClient{cfg: cfg}
}

// Stats returns a snapshot of connection and deduplication metrics.
func (c *PersistentClient) Stats() ClientStats {
	c.statsMu.Lock()
	defer c.statsMu.Unlock()
	return c.stats
}

// Close gracefully closes any currently cached persistent connection.
func (c *PersistentClient) Close() {
	c.connMu.Lock()
	defer c.connMu.Unlock()
	c.gracefulCloseConnLocked()
}

func (c *PersistentClient) stopIdleTimerLocked() {
	if c.idleTimer != nil {
		c.idleTimer.Stop()
		c.idleTimer = nil
	}
}

func (c *PersistentClient) scheduleIdleReleaseLocked() {
	c.stopIdleTimerLocked()
	if c.conn == nil || c.cfg.IdleRelease <= 0 {
		return
	}
	seq := c.activitySeq
	c.idleTimer = time.AfterFunc(c.cfg.IdleRelease, func() {
		c.connMu.Lock()
		defer c.connMu.Unlock()
		if c.conn == nil || c.activitySeq != seq {
			return
		}
		c.idleTimer = nil
		c.statsMu.Lock()
		c.stats.IdleReleases++
		c.statsMu.Unlock()
		c.gracefulCloseConnLocked()
	})
}

func (c *PersistentClient) closeConnLocked() {
	c.activitySeq++
	c.stopIdleTimerLocked()
	if c.conn != nil {
		_ = c.conn.Close()
		c.conn = nil
		c.reader = nil
		c.connKey = ""
		c.connOpenedAt = time.Time{}
		c.lastActiveAt = time.Time{}
		c.requestsOnConn = 0
	}
}

// gracefulCloseConnLocked sends a lightweight close control frame so the native
// single-instance Named Pipe server exits its keep-alive loop immediately
// instead of waiting for kKeepAliveIdleMs, then closes the handle.
func (c *PersistentClient) gracefulCloseConnLocked() {
	c.stopIdleTimerLocked()
	if c.conn == nil {
		return
	}
	_ = c.conn.SetDeadline(time.Now().Add(gracefulCloseTimeout))
	if n, err := c.conn.Write(gracefulCloseFrame); err == nil && n == len(gracefulCloseFrame) && c.reader != nil {
		_, _ = c.reader.ReadBytes('\n')
	}
	c.statsMu.Lock()
	c.stats.GracefulCloses++
	c.statsMu.Unlock()
	c.closeConnLocked()
}

func (c *PersistentClient) timeout() time.Duration {
	if c.cfg.ReadTimeout != nil {
		if d := c.cfg.ReadTimeout(); d > 0 {
			return d
		}
	}
	return 8 * time.Second
}

func (c *PersistentClient) currentPipeKey() string {
	if c.cfg.PipeKey != nil {
		return c.cfg.PipeKey()
	}
	return ""
}

func (c *PersistentClient) backoffDelay(round int) time.Duration {
	c.connMu.Lock()
	fails := c.consecutiveFail
	c.connMu.Unlock()
	shift := round
	if fails > shift {
		shift = fails
	}
	if shift > 4 {
		shift = 4
	}
	d := c.cfg.RetryDelay << uint(shift)
	if d > c.cfg.MaxBackoff {
		d = c.cfg.MaxBackoff
	}
	return d
}

// Do executes one IPC command. Concurrent read-only "state" calls with nil value
// are coalesced so only one pipe round trip runs at a time. Mutations are never
// deduplicated and are never replayed once delivered.
func (c *PersistentClient) Do(command string, value any) (Response, error) {
	return c.DoContext(context.Background(), command, value)
}

// DoContext executes one IPC command while honoring ctx cancellation for dial,
// retry backoff, singleflight waits, and in-flight pipe reads/writes.
func (c *PersistentClient) DoContext(ctx context.Context, command string, value any) (Response, error) {
	if ctx == nil {
		ctx = context.Background()
	}
	if err := ctx.Err(); err != nil {
		return Response{}, err
	}
	if command == "state" && value == nil {
		return c.doStateCoalescedContext(ctx)
	}
	return c.doWithRetryContext(ctx, command, value)
}

func (c *PersistentClient) doStateCoalescedContext(ctx context.Context) (Response, error) {
	c.inflightMu.Lock()
	if call := c.inflightState; call != nil {
		c.inflightMu.Unlock()
		c.statsMu.Lock()
		c.stats.CoalescedRequests++
		c.statsMu.Unlock()
		select {
		case <-call.done:
		case <-ctx.Done():
			return Response{}, ctx.Err()
		}
		if call.err != nil {
			return Response{}, call.err
		}
		// Give secondary coalesced waiters an independent decoded map so callers
		// can never race on concurrent map mutation, while sharing immutable RawJSON.
		var cloned map[string]any
		if len(call.resp.RawJSON) > 0 {
			_ = json.Unmarshal(call.resp.RawJSON, &cloned)
		}
		if cloned == nil {
			cloned = call.resp.Map
		}
		return Response{Map: cloned, RawJSON: call.resp.RawJSON}, nil
	}
	call := &inflightStateCall{done: make(chan struct{})}
	c.inflightState = call
	c.inflightMu.Unlock()

	resp, err := c.doWithRetryContext(ctx, "state", nil)

	call.resp = resp
	call.err = err
	close(call.done)

	c.inflightMu.Lock()
	if c.inflightState == call {
		c.inflightState = nil
	}
	c.inflightMu.Unlock()

	return resp, err
}

func (c *PersistentClient) doWithRetryContext(ctx context.Context, command string, value any) (Response, error) {
	readonly := command == "state"
	attempts := 2
	if readonly {
		attempts = 4
	}
	req := map[string]any{"version": 1, "command": command, "value": value}
	line, err := json.Marshal(req)
	if err != nil {
		return Response{}, err
	}
	line = append(line, '\n')

	var last error
	for round := 0; round < attempts; round++ {
		if err := ctx.Err(); err != nil {
			return Response{}, err
		}
		if round > 0 {
			timer := time.NewTimer(c.backoffDelay(round - 1))
			select {
			case <-timer.C:
			case <-ctx.Done():
				timer.Stop()
				return Response{}, ctx.Err()
			}
		}
		resp, delivered, reusedStale, err := c.roundTripContext(ctx, line)
		if err == nil {
			return resp, nil
		}
		if ctx.Err() != nil {
			return Response{}, ctx.Err()
		}
		last = err
		// If a reused persistent connection failed because the server closed an
		// idle keep-alive pipe before reading our request, immediately redial
		// without sleeping so fast reconnect has zero backoff latency.
		if reusedStale && (!delivered || readonly) {
			resp2, delivered2, _, err2 := c.roundTripContext(ctx, line)
			if err2 == nil {
				return resp2, nil
			}
			if ctx.Err() != nil {
				return Response{}, ctx.Err()
			}
			last = err2
			if delivered2 && !readonly {
				return Response{}, err2
			}
			continue
		}
		// Only a zero-byte write failure proves that a mutation was not sent.
		// After delivery only read-only commands may retry.
		if delivered && !readonly {
			return Response{}, err
		}
	}
	return Response{}, last
}

// roundTripContext executes a single write+read on the persistent connection (dialing
// if necessary) while honoring ctx cancellation. reusedStale is true when the failure
// happened on a previously established connection (e.g. server idle disconnect / broken pipe).
func (c *PersistentClient) roundTripContext(ctx context.Context, line []byte) (Response, bool, bool, error) {
	if err := ctx.Err(); err != nil {
		return Response{}, false, false, err
	}
	c.connMu.Lock()
	defer c.connMu.Unlock()
	if err := ctx.Err(); err != nil {
		return Response{}, false, false, err
	}

	c.activitySeq++
	c.stopIdleTimerLocked()

	targetKey := c.currentPipeKey()
	if c.conn != nil && c.connKey != targetKey {
		c.gracefulCloseConnLocked()
	}
	if c.conn != nil && !c.lastActiveAt.IsZero() && c.cfg.Now().Sub(c.lastActiveAt) >= c.cfg.IdleTTL {
		c.gracefulCloseConnLocked()
		c.statsMu.Lock()
		c.stats.IdleRotations++
		c.statsMu.Unlock()
	}

	reused := false
	if c.conn == nil {
		var (
			conn PipeConn
			err  error
		)
		if c.cfg.DialContext != nil {
			conn, err = c.cfg.DialContext(ctx)
		} else if c.cfg.Dial != nil {
			conn, err = c.cfg.Dial()
		} else {
			return Response{}, false, false, errors.New("pipe dialer not configured")
		}
		if err != nil {
			c.consecutiveFail++
			return Response{}, false, false, err
		}
		c.conn = conn
		c.reader = bufio.NewReaderSize(conn, c.cfg.ReaderBufferSize)
		c.connKey = targetKey
		c.connOpenedAt = c.cfg.Now()
		c.consecutiveFail = 0
		c.statsMu.Lock()
		c.stats.DialCount++
		c.statsMu.Unlock()
	} else {
		reused = true
		c.statsMu.Lock()
		c.stats.ReuseCount++
		c.statsMu.Unlock()
	}

	deadline := time.Now().Add(c.timeout())
	if ctxDeadline, ok := ctx.Deadline(); ok && ctxDeadline.Before(deadline) {
		deadline = ctxDeadline
	}
	if err := c.conn.SetDeadline(deadline); err != nil {
		c.closeConnLocked()
		if reused {
			c.recordReconnect()
		}
		return Response{}, false, reused, err
	}

	// Cancel in-flight overlapped pipe I/O immediately if ctx is cancelled.
	var stopCancel func() bool
	if ctx.Done() != nil {
		activeConn := c.conn
		stopCancel = context.AfterFunc(ctx, func() {
			_ = activeConn.SetDeadline(time.Now())
		})
		defer stopCancel()
	}

	n, err := c.conn.Write(line)
	if err == nil && n != len(line) {
		err = io.ErrShortWrite
	}
	if err != nil {
		c.closeConnLocked()
		if reused {
			c.recordReconnect()
		}
		if ctxErr := ctx.Err(); ctxErr != nil {
			return Response{}, n > 0, reused, ctxErr
		}
		return Response{}, n > 0, reused, err
	}
	delivered := true

	raw, err := c.reader.ReadBytes('\n')
	if err != nil {
		c.closeConnLocked()
		if reused {
			c.recordReconnect()
		}
		if ctxErr := ctx.Err(); ctxErr != nil {
			return Response{}, delivered, reused, ctxErr
		}
		// Even an empty EOF cannot distinguish idle closure from a lost reply
		// after a successful mutation. Only the caller may retry read-only state.
		return Response{}, delivered, reused, err
	}

	trimmed := bytes.TrimSpace(raw)
	if len(trimmed) == 0 {
		c.closeConnLocked()
		return Response{}, delivered, reused, io.ErrUnexpectedEOF
	}
	// Make an owned immutable copy of the trimmed JSON line so bufio.Reader
	// buffer reuse on subsequent reads never aliases RawJSON.
	rawCopy := make([]byte, len(trimmed))
	copy(rawCopy, trimmed)

	var out map[string]any
	if err := json.Unmarshal(rawCopy, &out); err != nil {
		c.closeConnLocked()
		return Response{}, delivered, reused, err
	}
	c.consecutiveFail = 0
	now := c.cfg.Now()
	c.lastActiveAt = now
	// The native settings server accepts bounded connections. Yield after a
	// bounded burst or max connection age, and arm the proactive idle release
	// timer so polling/idle clients never starve other callers.
	const maxRequestsPerConnection = 12
	c.requestsOnConn++
	if c.requestsOnConn >= maxRequestsPerConnection {
		c.gracefulCloseConnLocked()
	} else if c.cfg.MaxConnAge > 0 && !c.connOpenedAt.IsZero() && now.Sub(c.connOpenedAt) >= c.cfg.MaxConnAge {
		c.gracefulCloseConnLocked()
		c.statsMu.Lock()
		c.stats.MaxAgeRotations++
		c.statsMu.Unlock()
	} else {
		c.scheduleIdleReleaseLocked()
	}
	return Response{Map: out, RawJSON: rawCopy}, delivered, false, nil
}

func (c *PersistentClient) recordReconnect() {
	c.statsMu.Lock()
	c.stats.ReconnectCount++
	c.statsMu.Unlock()
}

// SameSnapshotRaw compares two raw JSON snapshot payloads while ignoring the
// top-level "renderFrames" counter. In steady-state polling, settings.cpp
// appends `,"renderFrames":<digits>}` at the end of the JSON object, so this
// compares raw bytes directly in O(N) with zero allocations and avoids full
// reflect.DeepEqual traversal. If either payload is empty or cannot be matched
// cleanly by the raw fast path, it returns (false, false) so the caller can
// fall back to structural comparison.
func SameSnapshotRaw(prevRaw, nextRaw []byte) (same bool, ok bool) {
	if len(prevRaw) == 0 || len(nextRaw) == 0 {
		return false, false
	}
	if bytes.Equal(prevRaw, nextRaw) {
		return true, true
	}
	pHead, pTail, pFound := stripRenderFramesSpan(prevRaw)
	nHead, nTail, nFound := stripRenderFramesSpan(nextRaw)
	if !pFound && !nFound {
		// Neither payload contains "renderFrames" and bytes differed.
		return false, true
	}
	if len(pHead)+len(pTail) != len(nHead)+len(nTail) {
		return false, true
	}
	// Compare (pHead + pTail) == (nHead + nTail) without allocating.
	if len(pHead) == len(nHead) {
		return bytes.Equal(pHead, nHead) && bytes.Equal(pTail, nTail), true
	}
	return compareConcat(pHead, pTail, nHead, nTail), true
}

func compareConcat(a1, a2, b1, b2 []byte) bool {
	if len(a1)+len(a2) != len(b1)+len(b2) {
		return false
	}
	i, j := 0, 0
	for {
		var ba, bb byte
		if i < len(a1) {
			ba = a1[i]
		} else if i-len(a1) < len(a2) {
			ba = a2[i-len(a1)]
		} else {
			return j == len(b1)+len(b2)
		}
		if j < len(b1) {
			bb = b1[j]
		} else {
			bb = b2[j-len(b1)]
		}
		if ba != bb {
			return false
		}
		i++
		j++
	}
}

var renderFramesKeyBytes = []byte(`"renderFrames":`)

// stripRenderFramesSpan finds `"renderFrames":<number>` in a JSON object and
// returns the prefix and suffix slices omitting that field (and its separator
// comma) without allocating. Fast-paths the trailing `,"renderFrames":<N>}`
// produced by C++ settings.cpp appendRenderFrames().
func stripRenderFramesSpan(raw []byte) (head, tail []byte, found bool) {
	idx := bytes.LastIndex(raw, renderFramesKeyBytes)
	if idx < 0 {
		return raw, nil, false
	}
	valStart := idx + len(renderFramesKeyBytes)
	for valStart < len(raw) && (raw[valStart] == ' ' || raw[valStart] == '\t') {
		valStart++
	}
	valEnd := valStart
	if valEnd < len(raw) && raw[valEnd] == '-' {
		valEnd++
	}
	digits := 0
	for valEnd < len(raw) && raw[valEnd] >= '0' && raw[valEnd] <= '9' {
		valEnd++
		digits++
	}
	// Handle optional fractional/exponent part for JSON numbers.
	if valEnd < len(raw) && raw[valEnd] == '.' {
		valEnd++
		for valEnd < len(raw) && raw[valEnd] >= '0' && raw[valEnd] <= '9' {
			valEnd++
		}
	}
	if digits == 0 {
		return raw, nil, false
	}
	// Check leading comma (most common: `,"renderFrames":123}`)
	start := idx
	end := valEnd
	if start > 0 && raw[start-1] == ',' {
		start--
	} else if end < len(raw) && raw[end] == ',' {
		end++
	}
	return raw[:start], raw[end:], true
}

// sameSnapshotMap is the pure-Go fallback structural comparison excluding renderFrames.
func sameSnapshotMap(previous, next map[string]any) bool {
	if previous == nil || next == nil {
		return false
	}
	visibleLen := func(m map[string]any) int {
		if _, ok := m["renderFrames"]; ok {
			return len(m) - 1
		}
		return len(m)
	}
	if visibleLen(previous) != visibleLen(next) {
		return false
	}
	for key, value := range next {
		if key == "renderFrames" {
			continue
		}
		old, ok := previous[key]
		if !ok || !reflect.DeepEqual(old, value) {
			return false
		}
	}
	return true
}
