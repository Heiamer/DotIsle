// Package core 提供与 Win32 / MyGo 视图壳解耦的控制中心纯 Go 逻辑核心，
// 用于在 Linux 与 Windows 双平台下执行确定性单元测试与边界校验。
package core

// DialogDismissGuard 管理保留模式模态弹窗的幂等关闭出口，
// 确保点击遮罩、按下 Escape、点击关闭/取消按钮均原子触发一次清理回调，
// 并在存在异步挂起锁（canDismiss 返回 false）时安全拦截关闭请求。
type DialogDismissGuard struct {
	open       bool
	canDismiss func() bool
	onDismiss  func()
}

// NewDialogDismissGuard 创建一个初始处于打开状态的弹窗关闭守卫。
func NewDialogDismissGuard(canDismiss func() bool, onDismiss func()) *DialogDismissGuard {
	return &DialogDismissGuard{
		open:       true,
		canDismiss: canDismiss,
		onDismiss:  onDismiss,
	}
}

// Open 返回弹窗当前是否仍处于打开状态。
func (g *DialogDismissGuard) Open() bool {
	if g == nil {
		return false
	}
	return g.open
}

// Dismiss 尝试关闭弹窗；若允许关闭且尚未关闭，则置为关闭并原子执行 onDismiss 一次。
// 返回 true 表示本次确实完成了关闭。
func (g *DialogDismissGuard) Dismiss() bool {
	if g == nil || !g.open {
		return false
	}
	if g.canDismiss != nil && !g.canDismiss() {
		return false
	}
	g.open = false
	if g.onDismiss != nil {
		g.onDismiss()
	}
	return true
}
