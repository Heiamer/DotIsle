package diagnostics

import (
	"strings"
	"sync"
	"time"
)

// Breadcrumb 记录控制中心的关键用户交互、页面切换、IPC 请求与错误提示轨迹，
// 用于在错误报告中精确还原问题复现步骤。所有文本在入队前均自动脱敏。
type Breadcrumb struct {
	Seq       uint64    `json:"seq"`
	Timestamp time.Time `json:"timestamp"`
	Kind      string    `json:"kind"`             // nav / ipc / toast / conn / error / panic / ui
	Target    string    `json:"target"`           // 页面名 / 命令名 / 配置键
	Detail    string    `json:"detail,omitempty"` // 脱敏后的结果或附注
	OK        bool      `json:"ok"`
}

// BreadcrumbRing 为线程安全的有界环形轨迹缓冲，零外部依赖、固定内存占用。
type BreadcrumbRing struct {
	mu       sync.RWMutex
	capacity int
	entries  []Breadcrumb
	nextSeq  uint64
}

func NewBreadcrumbRing(capacity int) *BreadcrumbRing {
	if capacity < 8 {
		capacity = 48
	}
	if capacity > 256 {
		capacity = 256
	}
	return &BreadcrumbRing{
		capacity: capacity,
		entries:  make([]Breadcrumb, 0, capacity),
	}
}

func (r *BreadcrumbRing) Push(kind, target, detail string, ok bool, now time.Time) Breadcrumb {
	if now.IsZero() {
		now = time.Now().UTC()
	} else {
		now = now.UTC()
	}
	kind = strings.TrimSpace(kind)
	if kind == "" {
		kind = "ui"
	}
	r.mu.Lock()
	defer r.mu.Unlock()
	r.nextSeq++
	ev := Breadcrumb{
		Seq:       r.nextSeq,
		Timestamp: now,
		Kind:      truncateUTF8(kind, 24),
		Target:    RedactText(strings.TrimSpace(target), 128),
		Detail:    RedactText(strings.TrimSpace(detail), 256),
		OK:        ok,
	}
	if len(r.entries) >= r.capacity {
		copy(r.entries, r.entries[1:])
		r.entries[len(r.entries)-1] = ev
	} else {
		r.entries = append(r.entries, ev)
	}
	return ev
}

func (r *BreadcrumbRing) Snapshot() []Breadcrumb {
	if r == nil {
		return nil
	}
	r.mu.RLock()
	defer r.mu.RUnlock()
	out := make([]Breadcrumb, len(r.entries))
	copy(out, r.entries)
	return out
}

func (r *BreadcrumbRing) Clear() {
	if r == nil {
		return
	}
	r.mu.Lock()
	defer r.mu.Unlock()
	r.entries = r.entries[:0]
}
