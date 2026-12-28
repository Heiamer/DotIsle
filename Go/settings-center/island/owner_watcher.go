package island

import "sync"

// IsManualStopExitCode 判断主进程退出码是否属于用户手动退出或系统关机。
// 崩溃类异常退出码（如 0xC0000005）返回 false，以便控制中心继续等待重启后的新主进程。
func IsManualStopExitCode(codeErr error, exitCode uint32) bool {
	return codeErr != nil ||
		exitCode == 0 ||
		exitCode == 1 ||
		exitCode == 0x40010004 ||
		exitCode == 0xC000013A
}

// ownerProcessWaiter 表示已打开的宿主进程监听句柄。
type ownerProcessWaiter interface {
	Wait() (exitCode uint32, codeErr error, exited bool)
	Close()
}

// OwnerWatcher 跟踪当前主进程 PID；当主进程因崩溃重启并更换 PID 时，
// 自动重置监听状态并重新挂载到新 PID，彻底避免单次 watching 布尔值永久锁死。
type OwnerWatcher struct {
	mu           sync.Mutex
	watchedPID   uint32
	gen          uint64
	openProcess  func(pid uint32) (ownerProcessWaiter, error)
	onManualStop func()
}

// NewOwnerWatcherWithOpener 创建支持自定义进程等待器（用于单测与跨平台验证）的监听管理器。
func NewOwnerWatcherWithOpener(openFn func(pid uint32) (ownerProcessWaiter, error), onManualStop func()) *OwnerWatcher {
	return &OwnerWatcher{
		openProcess:  openFn,
		onManualStop: onManualStop,
	}
}

// WatchedPID 返回当前正在监听的主进程 PID（0 表示未挂载或已重置）。
func (w *OwnerWatcher) WatchedPID() uint32 {
	w.mu.Lock()
	defer w.mu.Unlock()
	return w.watchedPID
}

// Watch 挂载监听指定主进程 PID。同 PID 调用幂等去重；若主进程已更换新 PID，
// 会切换到新 PID 并使旧协程退出事件自动失效。
func (w *OwnerWatcher) Watch(pid uint32) {
	if pid == 0 || w.openProcess == nil {
		return
	}
	w.mu.Lock()
	if w.watchedPID == pid {
		w.mu.Unlock()
		return
	}
	waiter, err := w.openProcess(pid)
	if err != nil || waiter == nil {
		w.mu.Unlock()
		return
	}
	w.watchedPID = pid
	w.gen++
	myGen := w.gen
	w.mu.Unlock()

	go func() {
		exitCode, codeErr, exited := waiter.Wait()
		waiter.Close()

		w.mu.Lock()
		stale := w.gen != myGen
		if !stale && w.watchedPID == pid {
			w.watchedPID = 0
		}
		cb := w.onManualStop
		w.mu.Unlock()

		if !stale && exited && IsManualStopExitCode(codeErr, exitCode) && cb != nil {
			cb()
		}
	}()
}
