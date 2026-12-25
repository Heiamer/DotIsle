package diagnostics

import (
	"strings"
	"sync"
	"time"
)

type ErrorCategory string

const (
	CategoryConfig  ErrorCategory = "config"
	CategoryPrefs   ErrorCategory = "prefs"
	CategoryHotkey  ErrorCategory = "hotkey"
	CategoryWidget  ErrorCategory = "widget"
	CategoryIPC     ErrorCategory = "ipc"
	CategoryRuntime ErrorCategory = "runtime"
)

type ErrorEvent struct {
	Seq       uint64        `json:"seq"`
	Timestamp time.Time     `json:"timestamp"`
	Category  ErrorCategory `json:"category"`
	Code      string        `json:"code"`
	Message   string        `json:"message"`
	Context   string        `json:"context,omitempty"`
	Source    string        `json:"source,omitempty"`
}

type ErrorRingSnapshot struct {
	Capacity      int          `json:"capacity"`
	TotalRecorded uint64       `json:"totalRecorded"`
	RetainedCount int          `json:"retainedCount"`
	DroppedCount  uint64       `json:"droppedCount"`
	Entries       []ErrorEvent `json:"entries"`
}

// ErrorRingBuffer is a bounded, thread-safe FIFO ring buffer for structured
// runtime error events. All messages and contexts are redacted before storage.
type ErrorRingBuffer struct {
	mu            sync.RWMutex
	capacity      int
	entries       []ErrorEvent
	nextSeq       uint64
	totalRecorded uint64
	droppedCount  uint64
}

func NewErrorRingBuffer(capacity int) *ErrorRingBuffer {
	if capacity < 1 {
		capacity = 64
	}
	if capacity > 1024 {
		capacity = 1024
	}
	return &ErrorRingBuffer{
		capacity: capacity,
		entries:  make([]ErrorEvent, 0, capacity),
	}
}

func (r *ErrorRingBuffer) Push(category ErrorCategory, code, message, ctx, source string, now time.Time) ErrorEvent {
	if now.IsZero() {
		now = time.Now().UTC()
	} else {
		now = now.UTC()
	}
	if category == "" {
		category = CategoryRuntime
	}
	code = strings.TrimSpace(code)
	if code == "" {
		code = "UNKNOWN_ERROR"
	}

	r.mu.Lock()
	defer r.mu.Unlock()
	r.nextSeq++
	ev := ErrorEvent{
		Seq:       r.nextSeq,
		Timestamp: now,
		Category:  category,
		Code:      truncateUTF8(code, 64),
		Message:   RedactText(message, 512),
		Context:   RedactText(ctx, 256),
		Source:    truncateUTF8(strings.TrimSpace(source), 64),
	}
	if len(r.entries) >= r.capacity {
		copy(r.entries, r.entries[1:])
		r.entries[len(r.entries)-1] = ev
		r.droppedCount++
	} else {
		r.entries = append(r.entries, ev)
	}
	r.totalRecorded++
	return ev
}

func (r *ErrorRingBuffer) Snapshot() ErrorRingSnapshot {
	r.mu.RLock()
	defer r.mu.RUnlock()
	entries := make([]ErrorEvent, len(r.entries))
	copy(entries, r.entries)
	return ErrorRingSnapshot{
		Capacity:      r.capacity,
		TotalRecorded: r.totalRecorded,
		RetainedCount: len(entries),
		DroppedCount:  r.droppedCount,
		Entries:       entries,
	}
}

func (r *ErrorRingBuffer) Latest() (ErrorEvent, bool) {
	r.mu.RLock()
	defer r.mu.RUnlock()
	if len(r.entries) == 0 {
		return ErrorEvent{}, false
	}
	return r.entries[len(r.entries)-1], true
}

func (r *ErrorRingBuffer) Clear() {
	r.mu.Lock()
	defer r.mu.Unlock()
	r.entries = r.entries[:0]
}
