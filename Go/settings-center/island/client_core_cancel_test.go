package island

import (
	"context"
	"errors"
	"io"
	"sync"
	"testing"
	"time"
)

type blockingPipeConn struct {
	mu       sync.Mutex
	deadline time.Time
	wake     chan struct{}
	closed   bool
}

func newBlockingPipeConn() *blockingPipeConn {
	return &blockingPipeConn{wake: make(chan struct{}, 4)}
}

func (b *blockingPipeConn) notify() {
	select {
	case b.wake <- struct{}{}:
	default:
	}
}

func (b *blockingPipeConn) Read(p []byte) (int, error) {
	for {
		b.mu.Lock()
		closed := b.closed
		dl := b.deadline
		b.mu.Unlock()
		if closed {
			return 0, io.EOF
		}
		if !dl.IsZero() {
			rem := time.Until(dl)
			if rem <= 0 {
				return 0, context.DeadlineExceeded
			}
			timer := time.NewTimer(rem)
			select {
			case <-timer.C:
				return 0, context.DeadlineExceeded
			case <-b.wake:
				timer.Stop()
			}
		} else {
			<-b.wake
		}
	}
}

func (b *blockingPipeConn) Write(p []byte) (int, error) {
	return len(p), nil
}

func (b *blockingPipeConn) Close() error {
	b.mu.Lock()
	b.closed = true
	b.mu.Unlock()
	b.notify()
	return nil
}

func (b *blockingPipeConn) SetDeadline(t time.Time) error {
	b.mu.Lock()
	b.deadline = t
	b.mu.Unlock()
	b.notify()
	return nil
}

func TestPersistentClientDoContextCancelsStalledReadPromptly(t *testing.T) {
	client := NewPersistentClient(PersistentClientConfig{
		DialContext: func(ctx context.Context) (PipeConn, error) {
			return newBlockingPipeConn(), nil
		},
		ReadTimeout: func() time.Duration { return 8 * time.Second },
		RetryDelay:  50 * time.Millisecond,
		MaxBackoff:  100 * time.Millisecond,
	})
	defer client.Close()

	ctx, cancel := context.WithCancel(context.Background())
	go func() {
		time.Sleep(60 * time.Millisecond)
		cancel()
	}()

	start := time.Now()
	_, err := client.DoContext(ctx, "widgetUpdate", map[string]any{"id": "w1"})
	elapsed := time.Since(start)
	if !errors.Is(err, context.Canceled) {
		t.Fatalf("expected context.Canceled, got %v", err)
	}
	if elapsed > 500*time.Millisecond {
		t.Fatalf("expected prompt cancellation under 500ms, took %v", elapsed)
	}
}

func TestPersistentClientDoContextCancelsDuringRetryBackoff(t *testing.T) {
	client := NewPersistentClient(PersistentClientConfig{
		DialContext: func(ctx context.Context) (PipeConn, error) {
			return nil, errors.New("pipe busy")
		},
		ReadTimeout: func() time.Duration { return 8 * time.Second },
		RetryDelay:  400 * time.Millisecond,
		MaxBackoff:  800 * time.Millisecond,
	})

	ctx, cancel := context.WithTimeout(context.Background(), 80*time.Millisecond)
	defer cancel()

	start := time.Now()
	_, err := client.DoContext(ctx, "state", nil)
	elapsed := time.Since(start)
	if !errors.Is(err, context.DeadlineExceeded) {
		t.Fatalf("expected context.DeadlineExceeded, got %v", err)
	}
	if elapsed > 400*time.Millisecond {
		t.Fatalf("expected backoff cancellation under 400ms, took %v", elapsed)
	}
}
