package island

import (
	"bufio"
	"bytes"
	"encoding/json"
	"io"
	"math"
	"reflect"
	"sync"
	"time"
)

// pipeReadTimeout bounds one reply read; a stalled island must not freeze the pump.
var pipeReadTimeout = 8 * time.Second

// State is one snapshot of the island reply, kept raw plus the fields every page reads.
type State struct {
	Version   string
	ProcessID uint32
	Settings  map[string]any
	Raw       map[string]any
	RawJSON   json.RawMessage
	Err       string
	Exited    bool // The connected native process exited; its UI host must stop too.
}

// Packet mirrors remote.rs Packet: the latest state plus the reply to a command.
type Packet struct {
	State *State
	Reply map[string]any
}

// pipeConn is the minimal transport contract shared by Windows overlapped named pipes
// and in-memory test pipes.
type pipeConn interface {
	io.ReadWriteCloser
	SetDeadline(t time.Time) error
}

// pipeClient maintains one mutex-guarded persistent pipe connection and reuses one
// 64 KiB bufio.Reader across consecutive requests.
type pipeClient struct {
	mu      sync.Mutex
	name    string
	conn    pipeConn
	reader  *bufio.Reader
	dial    func(name string) (pipeConn, error)
	timeout func() time.Duration
}

func newPipeClient(dial func(name string) (pipeConn, error), timeout func() time.Duration) *pipeClient {
	return &pipeClient{
		dial:    dial,
		timeout: timeout,
	}
}

func (c *pipeClient) resetLocked() {
	if c.conn != nil {
		_ = c.conn.Close()
		c.conn = nil
	}
	c.name = ""
}

// close terminates any cached pipe handle.
func (c *pipeClient) close() {
	c.mu.Lock()
	defer c.mu.Unlock()
	c.resetLocked()
}

// tryRoundTrip writes one newline-delimited v1 JSON request and reads one reply line,
// reusing the open pipe handle and 64 KiB reader when available. delivered reports
// whether request bytes were written to the pipe.
func (c *pipeClient) tryRoundTrip(name, command string, value any) (map[string]any, json.RawMessage, bool, error) {
	c.mu.Lock()
	defer c.mu.Unlock()

	if c.conn != nil && c.name != name {
		c.resetLocked()
	}
	freshConn := false
	if c.conn == nil {
		conn, err := c.dial(name)
		if err != nil {
			return nil, nil, false, err
		}
		c.conn = conn
		c.name = name
		freshConn = true
		if c.reader == nil {
			c.reader = bufio.NewReaderSize(conn, 1<<16)
		} else {
			c.reader.Reset(conn)
		}
	}

	// Never send sinceRevision on a freshly dialed connection so a restarted server
	// with a reset revision counter always returns a full snapshot (with PID/dataDir).
	payloadValue := value
	if freshConn && command == "state" {
		payloadValue = nil
	}
	req := map[string]any{"version": 1, "command": command, "value": payloadValue}
	line, err := json.Marshal(req)
	if err != nil {
		return nil, nil, false, err
	}
	line = append(line, '\n')

	d := pipeReadTimeout
	if c.timeout != nil {
		d = c.timeout()
	}
	if err := c.conn.SetDeadline(time.Now().Add(d)); err != nil {
		c.resetLocked()
		return nil, nil, false, err
	}
	n, err := c.conn.Write(line)
	if err != nil {
		c.resetLocked()
		return nil, nil, n > 0, err
	}
	delivered := true
	response, err := c.reader.ReadBytes('\n')
	if err != nil {
		c.resetLocked()
		return nil, nil, delivered, err
	}
	trimmed := bytes.TrimSpace(response)
	var out map[string]any
	if err := json.Unmarshal(trimmed, &out); err != nil {
		c.resetLocked()
		return nil, nil, delivered, err
	}
	return out, json.RawMessage(trimmed), delivered, nil
}

// requestRaw performs one pipe round trip with the Rust client's retry rules and
// returns both the decoded map and the trimmed raw JSON reply bytes.
// Mutations are never replayed once delivered; only read-only state requests may retry.
func (c *pipeClient) requestRaw(name, command string, value any) (map[string]any, json.RawMessage, error) {
	readonly := command == "state"
	attempts := 2
	if readonly {
		attempts = 4
	}
	var last error
	for round := 0; round < attempts; round++ {
		if round > 0 {
			time.Sleep(120 * time.Millisecond)
		}
		out, rawJSON, delivered, err := c.tryRoundTrip(name, command, value)
		if err == nil {
			return out, rawJSON, nil
		}
		last = err
		// A failed write means nothing was delivered: retrying even a mutation is safe.
		// After delivery only read-only commands may retry.
		if delivered && !readonly {
			return nil, nil, err
		}
	}
	return nil, nil, last
}

// request performs one pipe round trip with the Rust client's retry rules:
// mutations are never replayed once delivered; only read-only state requests may retry.
func (c *pipeClient) request(name, command string, value any) (map[string]any, error) {
	out, _, err := c.requestRaw(name, command, value)
	return out, err
}

func decode(raw map[string]any, rawJSON json.RawMessage) *State {
	s := &State{Raw: raw, RawJSON: rawJSON, Settings: map[string]any{}}
	if v, ok := raw["version"].(string); ok {
		s.Version = v
	}
	if v, ok := raw["processId"].(float64); ok {
		s.ProcessID = uint32(v)
	}
	if v, ok := raw["settings"].(map[string]any); ok {
		s.Settings = v
	}
	return s
}

func stateRevisionOf(m map[string]any) (uint64, bool) {
	if m == nil {
		return 0, false
	}
	v, ok := m["stateRevision"].(float64)
	if !ok || math.IsNaN(v) || math.IsInf(v, 0) || v <= 0 {
		return 0, false
	}
	return uint64(v), true
}

// pollTracker holds the incremental state-poll cursor used by worker().
type pollTracker struct {
	previous          map[string]any
	previousRaw       json.RawMessage
	lastRevision      uint64
	hasRevision       bool
	lastError         string
	sameSnapshotCalls int
}

// step executes one "state" poll, passing sinceRevision when known and skipping
// sameSnapshot() when the server replies with unchanged: true. Legacy servers that
// omit stateRevision fall back to full sameSnapshot() comparison.
func (p *pollTracker) step(reqFn func(command string, value any) (map[string]any, json.RawMessage, error)) (emit *State, raw map[string]any, delay time.Duration, unchanged bool, err error) {
	var reqValue any
	if p.hasRevision && p.lastError == "" && p.previous != nil {
		reqValue = map[string]any{"sinceRevision": p.lastRevision}
	}
	state, rawJSON, err := reqFn("state", reqValue)
	if err != nil {
		p.hasRevision = false
		delay = 600 * time.Millisecond
		if p.lastError != err.Error() {
			emit = &State{Err: err.Error()}
		}
		p.lastError = err.Error()
		return emit, nil, delay, false, err
	}
	if isUnchanged, _ := state["unchanged"].(bool); isUnchanged && p.previous != nil {
		if rev, ok := stateRevisionOf(state); ok {
			p.lastRevision = rev
			p.hasRevision = true
		}
		delay = pollInterval(p.previous)
		if p.lastError != "" {
			emit = decode(p.previous, p.previousRaw)
			p.lastError = ""
		}
		return emit, p.previous, delay, true, nil
	}
	if rev, ok := stateRevisionOf(state); ok {
		p.lastRevision = rev
		p.hasRevision = true
	} else {
		p.hasRevision = false
	}
	delay = pollInterval(state)
	p.sameSnapshotCalls++
	if p.lastError != "" || !sameSnapshot(p.previous, state) {
		emit = decode(state, rawJSON)
	}
	p.previous, p.previousRaw, p.lastError = state, rawJSON, ""
	return emit, state, delay, false, nil
}

// Parsed snapshots are immutable. Only the unused render counter is excluded;
// lyrics, commands, errors, settings and pending navigation always participate.
func sameSnapshot(previous, next map[string]any) bool {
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
