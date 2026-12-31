package desktop

import "time"

const (
	defaultWorkerGraceTimeout = 500 * time.Millisecond
	defaultWorkerKillTimeout  = 500 * time.Millisecond
)

// workerShutdownOutcome 描述桌面小组件子进程停机等待的最终收口结果。
type workerShutdownOutcome struct {
	Graceful bool
	Killed   bool
	TimedOut bool
}

// waitWorkerShutdown 在释放 Host 互斥锁后执行有界子进程退出等待：
// 先等待 graceTimeout 让子进程通过 stdin EOF 正常退出；超时则调用 killFn 强杀并再施加 killTimeout 有界收尾，
// 防止 stdout 读协程或其他阻塞调用把主进程退出 / WM_ENDSESSION 卡死 8 秒。
func waitWorkerShutdown(done <-chan error, killFn func(), graceTimeout, killTimeout time.Duration) workerShutdownOutcome {
	if done == nil {
		return workerShutdownOutcome{Graceful: true}
	}
	if graceTimeout <= 0 {
		graceTimeout = defaultWorkerGraceTimeout
	}
	if killTimeout <= 0 {
		killTimeout = defaultWorkerKillTimeout
	}

	graceTimer := time.NewTimer(graceTimeout)
	defer graceTimer.Stop()
	select {
	case <-done:
		return workerShutdownOutcome{Graceful: true}
	case <-graceTimer.C:
	}

	if killFn != nil {
		killFn()
	}

	killTimer := time.NewTimer(killTimeout)
	defer killTimer.Stop()
	select {
	case <-done:
		return workerShutdownOutcome{Killed: true}
	case <-killTimer.C:
		return workerShutdownOutcome{Killed: true, TimedOut: true}
	}
}
