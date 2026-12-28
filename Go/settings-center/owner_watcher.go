package main

import "sync"

// ownerWaitResult describes the outcome of waiting for an owning island process.
type ownerWaitResult struct {
	exited     bool
	manualStop bool
}

// isManualOwnerExitCode reports whether a Windows process exit code corresponds
// to a normal exit or user-initiated termination (Task Manager / taskbar close),
// as opposed to an unexpected crash that triggers self-heal restart.
func isManualOwnerExitCode(exitCode uint32, codeErr error) bool {
	return codeErr != nil || exitCode == 0 || exitCode == 1 || exitCode == 0x40010004 || exitCode == 0xC000013A
}

// ownerWatcher tracks the currently watched owning island PID and safely resets
// its watch state when the owner crashes and self-heals with a new PID.
type ownerWatcher struct {
	mu           sync.Mutex
	watching     bool
	watchedPID   uint32
	waitFn       func(pid uint32) (started bool, wait func() ownerWaitResult)
	onManualStop func()
}

func (w *ownerWatcher) Watch(pid uint32) bool {
	if w == nil || pid == 0 || w.waitFn == nil {
		return false
	}
	w.mu.Lock()
	if w.watching && w.watchedPID == pid {
		w.mu.Unlock()
		return false
	}
	started, wait := w.waitFn(pid)
	if !started || wait == nil {
		w.mu.Unlock()
		return false
	}
	w.watching = true
	w.watchedPID = pid
	w.mu.Unlock()

	go func(targetPID uint32) {
		res := wait()
		if res.exited && res.manualStop {
			if w.onManualStop != nil {
				w.onManualStop()
			}
			return
		}
		// 主进程崩溃退出（非手动退出）时清除监视状态，以便自愈重启后的新 PID 能重新挂载监视。
		w.mu.Lock()
		if w.watchedPID == targetPID {
			w.watching = false
			w.watchedPID = 0
		}
		w.mu.Unlock()
	}(pid)
	return true
}
