package diagnostics

import (
	"context"
	"encoding/json"
	"errors"
	"io"
	"os"
	"strings"
	"sync"
	"time"
)

// ConnErrorInfo retains structured IPC/pipe disconnection details for diagnostics
// and status queries without discarding error code, timestamp, or recent context.
type ConnErrorInfo struct {
	Code             string    `json:"code"`
	Reason           string    `json:"reason"`
	Command          string    `json:"command,omitempty"`
	Context          string    `json:"context,omitempty"`
	Timestamp        time.Time `json:"timestamp"`
	ConsecutiveFails int       `json:"consecutiveFails"`
	Retryable        bool      `json:"retryable"`
}

// ConnStatusSnapshot is a point-in-time view of IPC connectivity and recent failure history.
type ConnStatusSnapshot struct {
	Connected        bool           `json:"connected"`
	CurrentError     *ConnErrorInfo `json:"currentError,omitempty"`
	LastError        *ConnErrorInfo `json:"lastError,omitempty"`
	LastConnectedAt  *time.Time     `json:"lastConnectedAt,omitempty"`
	DisconnectCount  int            `json:"disconnectCount"`
	ReconnectCount   int            `json:"reconnectCount"`
	ConsecutiveFails int            `json:"consecutiveFails"`
}

// ClassifyConnError maps an IPC/pipe error into a structured ConnErrorInfo with a
// stable code, redacted reason/context, timestamp, and retryability hint.
func ClassifyConnError(err error, command, ctxDetail string, now time.Time) ConnErrorInfo {
	if now.IsZero() {
		now = time.Now().UTC()
	} else {
		now = now.UTC()
	}
	info := ConnErrorInfo{
		Code:      "IPC_DISCONNECTED",
		Command:   strings.TrimSpace(command),
		Context:   RedactText(ctxDetail, 256),
		Timestamp: now,
		Retryable: true,
	}
	if err == nil {
		info.Code = "NONE"
		info.Retryable = false
		return info
	}

	raw := strings.TrimSpace(err.Error())
	info.Reason = RedactText(raw, 512)
	lower := strings.ToLower(raw)

	var syntaxErr *json.SyntaxError
	var typeErr *json.UnmarshalTypeError
	switch {
	case errors.Is(err, os.ErrDeadlineExceeded) || errors.Is(err, context.DeadlineExceeded) ||
		strings.Contains(lower, "timeout") || strings.Contains(lower, "deadline exceeded"):
		info.Code = "PIPE_TIMEOUT"
		info.Retryable = true
	case errors.Is(err, os.ErrNotExist) || strings.Contains(lower, "未连接") ||
		strings.Contains(lower, "file not found") || strings.Contains(lower, "cannot find the file"):
		info.Code = "PIPE_NOT_FOUND"
		info.Retryable = true
	case strings.Contains(lower, "pipe busy") || strings.Contains(lower, "all pipe instances are busy"):
		info.Code = "PIPE_BUSY"
		info.Retryable = true
	case strings.Contains(lower, "access is denied") || errors.Is(err, os.ErrPermission):
		info.Code = "PIPE_ACCESS_DENIED"
		info.Retryable = false
	case strings.Contains(lower, "不匹配") || strings.Contains(lower, "mismatch"):
		info.Code = "INSTANCE_MISMATCH"
		info.Retryable = false
	case errors.Is(err, io.EOF) || errors.Is(err, io.ErrUnexpectedEOF) ||
		strings.Contains(lower, "broken pipe") || strings.Contains(lower, "pipe has been ended"):
		info.Code = "PIPE_EOF"
		info.Retryable = true
	case errors.As(err, &syntaxErr) || errors.As(err, &typeErr) || strings.Contains(lower, "invalid character"):
		info.Code = "PROTOCOL_DECODE_ERROR"
		info.Retryable = false
	default:
		info.Code = "PIPE_IO_ERROR"
		info.Retryable = true
	}
	return info
}

// ConnStatusTracker maintains thread-safe connection health and preserves the last
// disconnection details even after recovery for post-mortem diagnostics.
type ConnStatusTracker struct {
	mu               sync.RWMutex
	connected        bool
	everConnected    bool
	currentErr       *ConnErrorInfo
	lastErr          *ConnErrorInfo
	lastConnectedAt  *time.Time
	disconnectCount  int
	reconnectCount   int
	consecutiveFails int
}

func NewConnStatusTracker() *ConnStatusTracker {
	return &ConnStatusTracker{}
}

func cloneConnErr(in *ConnErrorInfo) *ConnErrorInfo {
	if in == nil {
		return nil
	}
	cp := *in
	return &cp
}

func (t *ConnStatusTracker) RecordFailure(info ConnErrorInfo) ConnErrorInfo {
	t.mu.Lock()
	defer t.mu.Unlock()
	if t.connected {
		t.disconnectCount++
	}
	t.connected = false
	t.consecutiveFails++
	info.ConsecutiveFails = t.consecutiveFails
	if info.Timestamp.IsZero() {
		info.Timestamp = time.Now().UTC()
	}
	cp := info
	t.currentErr = &cp
	cpLast := info
	t.lastErr = &cpLast
	return info
}

func (t *ConnStatusTracker) RecordConnected(now time.Time) {
	t.mu.Lock()
	defer t.mu.Unlock()
	if now.IsZero() {
		now = time.Now().UTC()
	} else {
		now = now.UTC()
	}
	if !t.connected && t.everConnected {
		t.reconnectCount++
	}
	t.connected = true
	t.everConnected = true
	t.consecutiveFails = 0
	t.currentErr = nil
	ts := now
	t.lastConnectedAt = &ts
}

func (t *ConnStatusTracker) Snapshot() ConnStatusSnapshot {
	t.mu.RLock()
	defer t.mu.RUnlock()
	var lastConn *time.Time
	if t.lastConnectedAt != nil {
		ts := *t.lastConnectedAt
		lastConn = &ts
	}
	return ConnStatusSnapshot{
		Connected:        t.connected,
		CurrentError:     cloneConnErr(t.currentErr),
		LastError:        cloneConnErr(t.lastErr),
		LastConnectedAt:  lastConn,
		DisconnectCount:  t.disconnectCount,
		ReconnectCount:   t.reconnectCount,
		ConsecutiveFails: t.consecutiveFails,
	}
}
