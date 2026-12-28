package mailbox

import (
	"context"
	"sync"
	"sync/atomic"
)

// PollGate 在控制中心托盘隐藏态暂停后台邮箱轮询，并在唤醒显示时立即恢复。
// 零值可直接安全使用，默认为隐藏态（需调用 SetVisible(true) 唤醒）。
type PollGate struct {
	visible atomic.Bool
	mu      sync.Mutex
	wakeCh  chan struct{}
}

// NewPollGate 创建指定初始可见状态的轮询门控器。
func NewPollGate(initialVisible bool) *PollGate {
	g := &PollGate{}
	g.visible.Store(initialVisible)
	return g
}

// Visible 返回当前是否处于可见可轮询状态。
func (g *PollGate) Visible() bool {
	return g.visible.Load()
}

// SetVisible 更新可见态；从隐藏切换至可见时广播唤醒全部等待中的轮询协程。
func (g *PollGate) SetVisible(visible bool) {
	prev := g.visible.Swap(visible)
	if visible && !prev {
		g.mu.Lock()
		if g.wakeCh != nil {
			close(g.wakeCh)
			g.wakeCh = nil
		}
		g.mu.Unlock()
	}
}

// WaitUntilVisible 在隐藏态挂起等待，直到窗口恢复可见或 ctx 被取消。
// 返回 true 表示当前可见且 ctx 未取消；返回 false 表示 ctx 已取消。
func (g *PollGate) WaitUntilVisible(ctx context.Context) bool {
	for !g.visible.Load() {
		g.mu.Lock()
		if g.visible.Load() {
			g.mu.Unlock()
			break
		}
		if g.wakeCh == nil {
			g.wakeCh = make(chan struct{})
		}
		ch := g.wakeCh
		g.mu.Unlock()

		select {
		case <-ctx.Done():
			return false
		case <-ch:
		}
	}
	return ctx.Err() == nil
}
