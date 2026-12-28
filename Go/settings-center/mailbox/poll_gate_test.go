package mailbox

import (
	"context"
	"sync/atomic"
	"testing"
	"time"
)

func TestPollGatePausesWhileHiddenAndResumesOnShow(t *testing.T) {
	gate := NewPollGate(false)
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()

	var polls atomic.Int32
	polledCh := make(chan struct{}, 8)
	done := make(chan struct{})

	go func() {
		defer close(done)
		for ctx.Err() == nil {
			if !gate.WaitUntilVisible(ctx) {
				return
			}
			polls.Add(1)
			select {
			case polledCh <- struct{}{}:
			default:
			}
			// 每次轮询后模拟回到隐藏态，验证隐藏态确实暂停不会继续空转
			gate.SetVisible(false)
		}
	}()

	// 隐藏态期间绝不能执行任何后台轮询
	select {
	case <-polledCh:
		t.Fatal("polled while hidden in tray")
	case <-time.After(60 * time.Millisecond):
	}
	if polls.Load() != 0 {
		t.Fatalf("polls while hidden = %d, want 0", polls.Load())
	}

	// 唤醒显示后必须立即恢复轮询
	gate.SetVisible(true)
	select {
	case <-polledCh:
	case <-time.After(500 * time.Millisecond):
		t.Fatal("did not resume polling after SetVisible(true)")
	}
	if polls.Load() != 1 {
		t.Fatalf("polls after first wake = %d, want 1", polls.Load())
	}

	// 再次处于隐藏态时应保持静默，直到二次唤醒
	select {
	case <-polledCh:
		t.Fatal("polled unexpectedly while hidden again")
	case <-time.After(60 * time.Millisecond):
	}

	gate.SetVisible(true)
	select {
	case <-polledCh:
	case <-time.After(500 * time.Millisecond):
		t.Fatal("did not resume polling on second wake")
	}

	// 隐藏态下取消上下文必须立刻安全退出，无 goroutine 泄漏
	cancel()
	select {
	case <-done:
	case <-time.After(500 * time.Millisecond):
		t.Fatal("poller did not exit promptly on context cancel")
	}
}
