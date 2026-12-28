package themes

import (
	"errors"
	"testing"
	"time"
)

func TestLibraryLoaderRetriesAfterCooldownAndCachesSuccess(t *testing.T) {
	now := time.Unix(1000, 0)
	loader := newLibraryLoader[int](2*time.Second, func() time.Time { return now })

	attempts := 0
	failErr := errors.New("transient load error")

	// 首次加载失败：记录错误并进入冷却期
	v, err := loader.getOrOpen(func() (*int, error) {
		attempts++
		return nil, failErr
	})
	if v != nil || !errors.Is(err, failErr) || attempts != 1 {
		t.Fatalf("first attempt = (%v, %v, attempts=%d), want failErr once", v, err, attempts)
	}

	// 冷却期内不重复尝试打开，直接返回上次错误
	now = now.Add(1 * time.Second)
	v, err = loader.getOrOpen(func() (*int, error) {
		attempts++
		x := 42
		return &x, nil
	})
	if v != nil || !errors.Is(err, failErr) || attempts != 1 {
		t.Fatalf("within cooldown = (%v, %v, attempts=%d), want cached failErr without retry", v, err, attempts)
	}

	// 冷却期满后允许重试并成功缓存，不再永久卡死在 libErr
	now = now.Add(2 * time.Second)
	v, err = loader.getOrOpen(func() (*int, error) {
		attempts++
		x := 42
		return &x, nil
	})
	if err != nil || v == nil || *v != 42 || attempts != 2 {
		t.Fatalf("after cooldown = (%v, %v, attempts=%d), want 42 on 2nd attempt", v, err, attempts)
	}

	// 成功后永久复用实例，不再重复打开
	now = now.Add(10 * time.Second)
	v2, err := loader.getOrOpen(func() (*int, error) {
		attempts++
		x := 99
		return &x, nil
	})
	if err != nil || v2 != v || attempts != 2 {
		t.Fatalf("cached success = (%v, %v, attempts=%d), want reused instance", v2, err, attempts)
	}
}
