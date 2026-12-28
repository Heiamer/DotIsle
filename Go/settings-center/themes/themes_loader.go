package themes

import "sync"

// cachedLoader 仅缓存成功加载后的模块句柄，绝不永久缓存瞬时错误，
// 以便后续调用在 DLL 恢复可用后自动重试成功。
type cachedLoader[T comparable] struct {
	mu   sync.Mutex
	val  T
	ok   bool
	open func() (T, error)
}

func (c *cachedLoader[T]) get() (T, error) {
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.ok {
		return c.val, nil
	}
	v, err := c.open()
	if err != nil {
		var zero T
		return zero, err
	}
	c.val = v
	c.ok = true
	return v, nil
}
