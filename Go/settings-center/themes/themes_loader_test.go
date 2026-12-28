package themes

import (
	"errors"
	"sync"
	"sync/atomic"
	"testing"
)

func TestCachedLoaderRetriesAfterTransientErrorAndCachesSuccess(t *testing.T) {
	var attempts atomic.Int32
	var leakedHandles atomic.Int32

	type fakeDLL struct {
		id int
	}

	loader := cachedLoader[*fakeDLL]{
		open: func() (*fakeDLL, error) {
			n := attempts.Add(1)
			// 模拟加载 DLL 后校验失败并在失败路径释放句柄
			leakedHandles.Add(1)
			if n <= 2 {
				leakedHandles.Add(-1)
				return nil, errors.New("transient load error")
			}
			return &fakeDLL{id: int(n)}, nil
		},
	}

	if got, err := loader.get(); err == nil || got != nil {
		t.Fatalf("attempt 1: got (%v, %v), want error", got, err)
	}
	if got, err := loader.get(); err == nil || got != nil {
		t.Fatalf("attempt 2: got (%v, %v), want error", got, err)
	}
	if leakedHandles.Load() != 0 {
		t.Fatalf("failed attempts leaked %d handles", leakedHandles.Load())
	}

	// 第 3 次并发调用必须重试成功且只加载一次
	const goroutines = 16
	var wg sync.WaitGroup
	results := make([]*fakeDLL, goroutines)
	errs := make([]error, goroutines)
	for i := 0; i < goroutines; i++ {
		wg.Add(1)
		go func(idx int) {
			defer wg.Done()
			results[idx], errs[idx] = loader.get()
		}(i)
	}
	wg.Wait()

	for i := 0; i < goroutines; i++ {
		if errs[i] != nil {
			t.Fatalf("goroutine %d unexpected error: %v", i, errs[i])
		}
		if results[i] == nil || results[i].id != 3 {
			t.Fatalf("goroutine %d got %+v, want cached DLL id=3", i, results[i])
		}
	}
	if attempts.Load() != 3 {
		t.Fatalf("attempts = %d, want 3 (2 failures + 1 cached success)", attempts.Load())
	}
	if leakedHandles.Load() != 1 {
		t.Fatalf("live handles = %d, want 1", leakedHandles.Load())
	}
}
