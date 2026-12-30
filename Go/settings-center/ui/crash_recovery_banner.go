package ui

import (
	"fmt"
	"path/filepath"
	"strings"

	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// crashRecoveryBannerModel 是崩溃熔断与恢复提示横幅/弹窗的纯 Go 视图模型（零 UI 副作用）。
type crashRecoveryBannerModel struct {
	Visible     bool
	CircuitOpen bool
	Title       string
	Notice      string
	BundlePath  string
	PathSummary string
	CanOpenDir  bool
	CanCopyPath bool
	Height      float32
}

// buildCrashRecoveryBannerModel 将 App 的崩溃熔断与诊断包状态映射为纯展示模型。
// 严格遵循零伪造原则：bundlePath 为空时禁用打开目录与复制路径，绝不拼接虚假路径。
func buildCrashRecoveryBannerModel(circuitOpen bool, bundlePath, notice string, width float32) crashRecoveryBannerModel {
	cleanPath := strings.TrimSpace(bundlePath)
	cleanNotice := strings.TrimSpace(notice)
	if !circuitOpen && cleanNotice == "" {
		return crashRecoveryBannerModel{}
	}

	m := crashRecoveryBannerModel{
		Visible:     true,
		CircuitOpen: circuitOpen,
		BundlePath:  cleanPath,
		CanOpenDir:  cleanPath != "",
		CanCopyPath: cleanPath != "",
	}
	if circuitOpen {
		m.Title = "灵动岛主程序已触发崩溃熔断"
		if cleanNotice != "" {
			m.Notice = cleanNotice
		} else {
			m.Notice = "检测到主程序短时间内连续异常退出，已暂停自动重启；可查看诊断包或手动重置熔断并重启。"
		}
	} else {
		m.Title = "灵动岛主程序正在自愈恢复"
		m.Notice = cleanNotice
	}

	if cleanPath != "" {
		base := filepath.Base(cleanPath)
		if base == "" || base == "." {
			base = cleanPath
		}
		if width > 0 && width < 760 {
			m.PathSummary = "诊断包：" + base
		} else {
			m.PathSummary = "诊断包：" + cleanPath
		}
	}

	if width > 0 && width < 760 {
		m.Height = 104
		if cleanPath != "" {
			m.Height = 124
		}
	} else {
		m.Height = 68
		if cleanPath != "" {
			m.Height = 86
		}
	}
	return m
}

func (a *App) crashRecoveryBannerHeight(bodyW float32) float32 {
	if a == nil {
		return 0
	}
	return buildCrashRecoveryBannerModel(a.CrashCircuitOpen, a.CrashBundlePath, a.RecoveryNotice, bodyW).Height
}

func (a *App) openCrashBundleDirAction() {
	path := strings.TrimSpace(a.CrashBundlePath)
	if path == "" {
		a.pushToast("当前尚无可用的崩溃诊断包路径，可先点击「导出诊断包」")
		return
	}
	if a.OnOpenCrashBundleDir == nil {
		a.pushToast("当前环境未配置打开诊断目录能力，请手动查看：" + path)
		return
	}
	if err := a.OnOpenCrashBundleDir(path); err != nil {
		a.pushToast("打开诊断包目录失败：" + err.Error())
		return
	}
	a.pushToast("已打开崩溃诊断包所在目录")
}

func (a *App) copyCrashBundlePathAction() {
	path := strings.TrimSpace(a.CrashBundlePath)
	if path == "" {
		a.pushToast("当前尚无可用的崩溃诊断包路径")
		return
	}
	copyFn := a.OnCopyCrashBundlePath
	if copyFn == nil {
		copyFn = copyTextToClipboard
	}
	if !copyFn(path) {
		a.pushToast("复制诊断包路径失败，请检查剪贴板权限")
		return
	}
	a.pushToast("已复制诊断包路径")
}

func (a *App) resetCrashCircuitAction() {
	if a.OnResetCrashCircuit != nil {
		if err := a.OnResetCrashCircuit(); err != nil {
			a.pushToast("重置熔断并重启失败：" + err.Error())
			return
		}
		a.showOfflineRecovery = false
		a.pushToast("已重置崩溃熔断，正在重启并重新连接灵动岛…")
		a.Refresh()
		return
	}
	if a.OnLaunchCore == nil {
		a.pushToast("当前环境未配置主程序重启器，请手动启动 LyricIsland.exe")
		return
	}
	if err := a.OnLaunchCore(); err != nil {
		a.pushToast("重启灵动岛主程序失败：" + err.Error())
		return
	}
	if a.OnReconnect != nil {
		a.OnReconnect()
	}
	a.showOfflineRecovery = false
	a.pushToast("已触发主程序重启并重新连接…")
	a.Refresh()
}

// crashRecoveryBanner60 在控制中心顶栏下方渲染崩溃熔断 / 异常恢复警告横幅。
// 非熔断且无恢复提示时返回 0 高度，保持受保护布局完全不变。
func (a *App) crashRecoveryBanner60(t *tokens60, x, y, w float32) float32 {
	m := buildCrashRecoveryBannerModel(a.CrashCircuitOpen, a.CrashBundlePath, a.RecoveryNotice, w)
	if !m.Visible || m.Height <= 0 {
		return 0
	}

	accent := t.orange
	if m.CircuitOpen {
		accent = t.red
	}
	compact := w < 760
	padX := float32(16)
	bannerW := max(float32(320), w-padX*2)
	bannerH := m.Height - 10
	bx := x + padX
	by := y + 5

	ui.Box().Key("crash-recovery-banner-60").Style(
		s.Position(s.Absolute), s.Left(bx), s.Top(by), s.Width(bannerW), s.Height(bannerH),
		s.Radius(themes.RadiusControl60),
		s.Background(AlphaCol(accent, 0.11)),
		s.BorderWidth(1), s.BorderColor(AlphaCol(accent, 0.34)),
		s.Overflow(s.Clip),
	).Children(func() {
		icon60("warning", 14, 13, 18, accent).IgnoreInput(true)

		textW := bannerW - 44
		if !compact {
			btnGroupW := float32(142)
			if m.CanOpenDir {
				btnGroupW += 116 + 88
			}
			textW = max(float32(160), bannerW-44-btnGroupW-16)
		}

		label60(m.Title, 40, 10, 13, accent, 600, textW).Style(s.Overflow(s.Clip))
		label60(m.Notice, 40, 30, 11.5, t.text, 400, textW).Style(s.Overflow(s.Clip))
		if m.PathSummary != "" {
			label60(m.PathSummary, 40, 50, 11, t.secondary, 400, textW).Style(s.Overflow(s.Clip)).Tooltip(m.BundlePath)
		}

		if compact {
			btnY := bannerH - 36
			curX := float32(40)
			if m.CanOpenDir {
				Button60(t, "crash-banner-open-dir", curX, btnY, 106, 28, "打开诊断目录", "", ButtonKindSecondary, true, a.openCrashBundleDirAction)
				curX += 112
			}
			if m.CanCopyPath {
				Button60(t, "crash-banner-copy-path", curX, btnY, 82, 28, "复制路径", "", ButtonKindSecondary, true, a.copyCrashBundlePathAction)
				curX += 88
			}
			Button60(t, "crash-banner-reset", curX, btnY, min(float32(138), max(float32(104), bannerW-curX-12)), 28, "重置熔断并重启", "", ButtonKindPrimary, true, a.resetCrashCircuitAction)
		} else {
			btnY := (bannerH - 30) / 2
			rightX := bannerW - 12
			resetW := float32(134)
			rightX -= resetW
			Button60(t, "crash-banner-reset", rightX, btnY, resetW, 30, "重置熔断并重启", "", ButtonKindPrimary, true, a.resetCrashCircuitAction)
			if m.CanCopyPath {
				copyW := float32(82)
				rightX -= copyW + 8
				Button60(t, "crash-banner-copy-path", rightX, btnY, copyW, 30, "复制路径", "", ButtonKindSecondary, true, a.copyCrashBundlePathAction)
			}
			if m.CanOpenDir {
				openW := float32(108)
				rightX -= openW + 8
				Button60(t, "crash-banner-open-dir", rightX, btnY, openW, 30, "打开诊断目录", "", ButtonKindSecondary, true, a.openCrashBundleDirAction)
			}
		}
	})

	_ = fmt.Sprintf
	return m.Height
}
