package ui

import (
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"time"

	"dotisle/settings/applog"
	"dotisle/settings/diagnostics"
	"dotisle/settings/i18n"
	"dotisle/settings/island"
	"github.com/egoist/mygo/ui"
)

const (
	maxErrorHistory              = 50
	healthBannerHeight60         = float32(42)
	healthBannerDisconnectHeight = float32(58)
	healthBannerGap60            = float32(10)

	dotisleIssuesURL = "https://github.com/Heiamer/DotIsle/issues"
	dotisleDocsURL   = "https://github.com/Heiamer/DotIsle#readme"
)

type healthLevel int

const (
	healthHealthy healthLevel = iota
	healthConnecting
	healthDegraded
	healthDisconnected
)

// HostHealth summarizes circuit-breaker and backoff state for a supervised host
// (either the native C++ island renderer or the Go desktop widget host).
type HostHealth struct {
	Running             bool
	Tripped             bool
	ConsecutiveFailures int
	LastError           string
	NextRetryAt         time.Time
	LogPath             string
}

type healthStatus struct {
	level     healthLevel
	label     string
	title     string
	detail    string
	lastError string
	key       string
	canRetry  bool
	logPath   string
}

// SetDesktopHostHealth updates the Control Center's view of the desktop widget
// host supervisor and surfaces a persistent recovery banner when tripped.
func (a *App) SetDesktopHostHealth(health HostHealth) {
	a.DesktopHostHealth = health
	if health.Tripped {
		if !a.lastRecordedDesktopTripped {
			a.lastRecordedDesktopTripped = true
			a.healthBannerDismissedKey = ""
			msg := strings.TrimSpace(health.LastError)
			if msg == "" {
				msg = fmt.Sprintf("桌面组件宿主连续崩溃 %d 次，已暂停自动重启", health.ConsecutiveFailures)
			}
			a.recordError("桌面组件", msg)
		}
	} else {
		a.lastRecordedDesktopTripped = false
		if a.healthStatus60().level == healthHealthy {
			a.healthBannerDismissedKey = ""
		}
	}
	a.Refresh()
}

func (a *App) renderHostHealth() HostHealth {
	if a.State == nil {
		return HostHealth{}
	}
	raw, _ := a.State["renderHealth"].(map[string]any)
	if raw == nil {
		return HostHealth{}
	}
	var h HostHealth
	h.Tripped, _ = raw["tripped"].(bool)
	switch v := raw["failures"].(type) {
	case float64:
		h.ConsecutiveFailures = int(v)
	case int:
		h.ConsecutiveFailures = v
	}
	h.LastError = strings.TrimSpace(stateString(raw, "", "lastError"))
	h.LogPath = strings.TrimSpace(stateString(raw, "", "logPath"))
	return h
}

func (a *App) backendLastError() string {
	return strings.TrimSpace(stateString(a.State, "", "lastError"))
}

// healthStatus60 derives the live Control Center health from a.Connected,
// a.ConnErr, a.packetAt, a.State["lastError"], and host circuit-breaker states.
func (a *App) healthStatus60() healthStatus {
	connErr := strings.TrimSpace(a.ConnErr)
	lastErr := a.backendLastError()
	renderHealth := a.renderHostHealth()
	desktopHealth := a.DesktopHostHealth

	if !a.Connected {
		if connErr == "" && a.packetAt.IsZero() {
			return healthStatus{
				level:  healthConnecting,
				label:  "正在连接灵动岛…",
				title:  "正在连接灵动岛…",
				detail: "正在等待灵动岛核心服务响应",
				key:    "connecting",
			}
		}
		detail := ""
		if connErr != "" {
			detail = mapBackendError("连接", connErr).Summary
		} else if lastErr != "" {
			detail = mapBackendError("运行", lastErr).Summary
		}
		if detail == "" {
			detail = "灵动岛未连接，请先启动主程序。"
		}
		st := healthStatus{
			level:     healthDisconnected,
			label:     "灵动岛未连接",
			title:     "灵动岛未连接",
			detail:    detail,
			lastError: lastErr,
			key:       "disconnected|" + connErr + "|" + lastErr,
		}
		if desktopHealth.Tripped {
			st.canRetry = true
			st.logPath = desktopHealth.LogPath
			st.key += fmt.Sprintf("|desktop-tripped-%d", desktopHealth.ConsecutiveFailures)
		}
		return st
	}
	if renderHealth.Tripped || desktopHealth.Tripped {
		var titles []string
		var details []string
		var logPath string
		if renderHealth.Tripped {
			titles = append(titles, "灵动岛渲染已暂停")
			if renderHealth.LastError != "" {
				details = append(details, fmt.Sprintf("渲染连续失败 %d 次（%s）", renderHealth.ConsecutiveFailures, renderHealth.LastError))
			} else if renderHealth.ConsecutiveFailures > 0 {
				details = append(details, fmt.Sprintf("渲染连续失败 %d 次", renderHealth.ConsecutiveFailures))
			}
			logPath = renderHealth.LogPath
		}
		if desktopHealth.Tripped {
			titles = append(titles, "桌面组件宿主已暂停")
			if desktopHealth.LastError != "" {
				details = append(details, desktopHealth.LastError)
			} else if desktopHealth.ConsecutiveFailures > 0 {
				details = append(details, fmt.Sprintf("组件宿主连续崩溃 %d 次", desktopHealth.ConsecutiveFailures))
			}
			if logPath == "" {
				logPath = desktopHealth.LogPath
			}
		}
		if logPath == "" {
			if renderHealth.Tripped {
				logPath = filepath.Join(applog.LogsDir(a.resolvedDataDir()), "island-render.log")
			} else {
				logPath = filepath.Join(applog.LogsDir(a.resolvedDataDir()), "desktop-host.log")
			}
		}
		return healthStatus{
			level:     healthDegraded,
			label:     "运行已暂停",
			title:     strings.Join(titles, " · "),
			detail:    strings.Join(details, "；"),
			lastError: lastErr,
			key:       fmt.Sprintf("breaker|%v|%d|%v|%d", renderHealth.Tripped, renderHealth.ConsecutiveFailures, desktopHealth.Tripped, desktopHealth.ConsecutiveFailures),
			canRetry:  true,
			logPath:   logPath,
		}
	}
	if connErr != "" || lastErr != "" {
		raw := lastErr
		if raw == "" {
			raw = connErr
		}
		detail := mapBackendError("运行", raw).Summary
		return healthStatus{
			level:     healthDegraded,
			label:     "运行异常",
			title:     "灵动岛报告运行异常",
			detail:    detail,
			lastError: lastErr,
			key:       "degraded|" + connErr + "|" + lastErr,
		}
	}
	return healthStatus{
		level: healthHealthy,
		label: "灵动岛运行中",
		title: "运行正常",
	}
}

func (s healthStatus) semanticColor(t *tokens60) uint32 {
	switch s.level {
	case healthDisconnected:
		return t.red
	case healthConnecting, healthDegraded:
		return t.orange
	default:
		return t.green
	}
}

func healthBannerHeight60For(st healthStatus) float32 {
	if st.level == healthDisconnected {
		return healthBannerDisconnectHeight
	}
	return healthBannerHeight60
}

func (a *App) healthBannerVisible60() (healthStatus, bool) {
	st := a.healthStatus60()
	if st.level == healthHealthy || st.level == healthConnecting {
		return st, false
	}
	if st.level == healthDisconnected {
		return st, true
	}
	if !st.canRetry && a.healthBannerDismissedKey != "" && a.healthBannerDismissedKey == st.key {
		return st, false
	}
	return st, true
}

func (a *App) retryTrippedHost() {
	restarted := false
	if a.DesktopHostHealth.Tripped {
		a.DesktopHostHealth.Tripped = false
		a.DesktopHostHealth.ConsecutiveFailures = 0
		a.DesktopHostHealth.LastError = ""
		a.lastRecordedDesktopTripped = false
		if a.OnRetryDesktopHost != nil {
			a.OnRetryDesktopHost()
		}
		restarted = true
	}
	if a.renderHostHealth().Tripped {
		a.command("renderRetry", nil)
		restarted = true
	}
	a.healthBannerDismissedKey = ""
	if restarted {
		a.pushToast("已触发宿主重试")
	}
	a.Refresh()
}

func (a *App) openHostLog() {
	st := a.healthStatus60()
	target := strings.TrimSpace(st.logPath)
	if target != "" {
		if _, err := os.Stat(target); err == nil {
			if openErr := openExternalFn(target); openErr != nil {
				a.reportMappedError("日志", "打开日志文件", openErr)
			}
			return
		}
	}
	logsDir := applog.LogsDir(a.resolvedDataDir())
	if err := os.MkdirAll(logsDir, 0o700); err != nil {
		a.reportMappedError("日志", "创建日志目录", err)
		return
	}
	if err := openExternalFn(logsDir); err != nil {
		a.reportMappedError("日志", "打开日志目录", err)
	}
}

func (a *App) dismissOrClearHealthBanner() {
	st := a.healthStatus60()
	a.healthBannerDismissedKey = st.key
	if st.lastError != "" {
		a.command("clearError", nil)
	}
	a.Refresh()
}

// recordError appends an entry to the bounded error history buffer (newest first).
func (a *App) recordError(source, message string) {
	ue := mapBackendError(source, message)
	a.recordErrorDetail(source, ue.Summary, ue.Raw)
}

// recordErrorDetail stores both the plain Chinese user summary and the raw
// technical detail in the bounded error history buffer (newest first).
func (a *App) recordErrorDetail(source, message, detail string) {
	msg := strings.TrimSpace(message)
	det := strings.TrimSpace(detail)
	if msg == "" {
		return
	}
	src := strings.TrimSpace(source)
	if src == "" {
		src = "运行错误"
	}
	a.errorNextID++
	entry := diagnostics.ErrorEntry{
		ID:        a.errorNextID,
		Timestamp: time.Now(),
		Source:    src,
		Message:   msg,
		Detail:    det,
	}
	next := make([]diagnostics.ErrorEntry, 0, min(len(a.errorHistory)+1, maxErrorHistory))
	next = append(next, entry)
	limit := maxErrorHistory - 1
	if len(a.errorHistory) < limit {
		limit = len(a.errorHistory)
	}
	next = append(next, a.errorHistory[:limit]...)
	a.errorHistory = next
}

func (a *App) clearErrorHistory() {
	a.errorHistory = nil
	a.errorExpanded = nil
	a.errorDrawerScroll = ui.ScrollState{}
	if a.backendLastError() != "" {
		a.command("clearError", nil)
	}
	a.Refresh()
}

func (a *App) toggleErrorDetail(id int) {
	if a.errorExpanded == nil {
		a.errorExpanded = map[int]bool{}
	}
	a.errorExpanded[id] = !a.errorExpanded[id]
	a.Refresh()
}

func (a *App) openErrorDrawer() {
	a.errorDrawerOpen = true
	a.paletteOpen = false
	a.Refresh()
}

func (a *App) closeErrorDrawer() {
	a.errorDrawerOpen = false
	a.Refresh()
}

func formatErrorEntry(e diagnostics.ErrorEntry) string {
	base := fmt.Sprintf("[%s] [%s] %s", e.Timestamp.Format("2006-01-02 15:04:05"), e.Source, e.Message)
	if e.Detail != "" && e.Detail != e.Message {
		return fmt.Sprintf("%s (技术详情: %s)", base, e.Detail)
	}
	return base
}

func (a *App) copyErrorEntry(e diagnostics.ErrorEntry) {
	if err := copyClipboardFn(formatErrorEntry(e)); err != nil {
		ue := mapUIError("复制", err)
		logMappedError("剪贴板", ue)
		a.pushToast(ue.Summary)
		return
	}
	a.pushToast("已复制错误信息")
}

func (a *App) copyAllErrors() {
	if len(a.errorHistory) == 0 {
		a.pushToast("暂无可复制的错误记录")
		return
	}
	lines := make([]string, 0, len(a.errorHistory))
	for _, e := range a.errorHistory {
		lines = append(lines, formatErrorEntry(e))
	}
	if err := copyClipboardFn(strings.Join(lines, "\n")); err != nil {
		ue := mapUIError("复制", err)
		logMappedError("剪贴板", ue)
		a.pushToast(ue.Summary)
		return
	}
	a.pushToast(i18n.Tf("center.toast.copied_error_count", len(lines)))
}

func (a *App) resolvedDataDir() string {
	if a.Data != "" {
		return a.Data
	}
	return island.DataDir("")
}

func (a *App) openDataFolder() {
	dir := a.resolvedDataDir()
	if err := os.MkdirAll(dir, 0o700); err != nil {
		a.reportMappedError("数据目录", "打开目录", err)
		return
	}
	if err := openExternalFn(dir); err != nil {
		a.reportMappedError("数据目录", "打开目录", err)
	}
}

func (a *App) openSupportLink(source, target string) {
	if err := openExternalFn(target); err != nil {
		a.reportMappedError(source, "打开链接", err)
	}
}

// exportDiagnosticsBundle runs collectLogs and writes a sanitized zip archive
// off the UI thread so MyGo frames stay responsive.
func (a *App) exportDiagnosticsBundle() {
	if a.diagnosticsExporting {
		return
	}
	a.diagnosticsExporting = true
	a.Refresh()

	dataDir := a.resolvedDataDir()
	tempDir := os.Getenv("TEMP")
	if tempDir == "" {
		tempDir = os.TempDir()
	}
	version := stateString(a.State, stateString(a.State, "1.0.0", "version"), "bundleVersion")
	connected := a.Connected
	connErr := a.ConnErr
	lastErr := a.backendLastError()
	drawerCopy := append([]diagnostics.ErrorEntry(nil), a.errorHistory...)
	requestFn := a.onRequest
	if requestFn == nil {
		requestFn = island.Request
	}

	finish := func(zipPath string, err error) {
		a.diagnosticsExporting = false
		if err != nil {
			a.reportMappedError("诊断导出", "导出诊断包", err)
			return
		}
		if revealErr := revealExplorerFn(zipPath); revealErr != nil {
			ue := mapUIError("打开目录", revealErr)
			logMappedError("诊断导出", ue)
			msg := fmt.Sprintf("诊断包已导出至 %s，但无法自动打开所在文件夹，请手动前往查看。", filepath.Base(zipPath))
			a.recordErrorDetail("诊断导出", msg, ue.Raw)
			a.pushToast(msg)
			return
		}
		a.pushToast(i18n.Tf("center.toast.diag_exported", filepath.Base(zipPath)))
	}

	run := func() (string, error) {
		reply, collectErr := requestFn("collectLogs", nil)
		return diagnostics.ExportBundle(diagnostics.BundleInput{
			DataDir:          dataDir,
			TempDir:          tempDir,
			AppVersion:       version,
			Connected:        connected,
			ConnErr:          connErr,
			LastError:        lastErr,
			CollectLogsReply: reply,
			CollectLogsErr:   collectErr,
			DrawerErrors:     drawerCopy,
		})
	}

	// In headless unit tests without a native window, complete synchronously so
	// tests don't depend on mygo's main event loop.
	if a.Win == nil {
		zipPath, err := run()
		finish(zipPath, err)
		return
	}
	a.startAsync(func() {
		zipPath, err := run()
		a.applyAsync(func() {
			finish(zipPath, err)
		})
	})
}

func (a *App) runIslandRecovery(action string, run func() (map[string]any, error)) {
	if a.islandRecovering {
		return
	}
	a.islandRecovering = true
	a.islandRecoveryAction = action
	a.Refresh()

	finish := func(state map[string]any, err error) {
		a.islandRecovering = false
		a.islandRecoveryAction = ""
		if err != nil {
			a.ApplyPacket(nil, false, err.Error())
			return
		}
		if state != nil {
			a.ApplyPacket(state, true, "")
			return
		}
		a.Refresh()
	}

	if a.Win == nil {
		state, err := run()
		finish(state, err)
		return
	}
	a.startAsync(func() {
		state, err := run()
		a.applyAsync(func() {
			finish(state, err)
		})
	})
}

func (a *App) reconnectIsland() {
	wakeFn := a.onWakeIsland
	if wakeFn == nil {
		wakeFn = island.Wake
	}
	requestFn := a.onRequest
	if requestFn == nil {
		requestFn = island.Request
	}
	a.runIslandRecovery("reconnect", func() (map[string]any, error) {
		wakeFn()
		return requestFn("state", nil)
	})
}

func (a *App) launchIsland() {
	launchFn := a.onLaunchIsland
	if launchFn == nil {
		launchFn = island.Launch
	}
	requestFn := a.onRequest
	if requestFn == nil {
		requestFn = island.Request
	}
	dataDir := a.resolvedDataDir()
	a.runIslandRecovery("launch", func() (map[string]any, error) {
		if err := launchFn(dataDir); err != nil {
			return nil, err
		}
		return requestFn("state", nil)
	})
}

// healthBanner60 draws the inline top status/recovery banner in view60 when
// disconnected or reporting lastError / ConnErr.
func (a *App) healthBanner60(c *ui.Context, t *tokens60, x, y, w, h float32, st healthStatus) {
	sem := st.semanticColor(t)
	bgAlpha := 0.08
	borderAlpha := 0.24
	if t.dark {
		bgAlpha = 0.16
		borderAlpha = 0.38
	}
	banner := ui.Box(c).Key("health-banner-60").Absolute().Left(x).Top(y).Width(w).Height(h).
		Radius(12).Background(AlphaCol(sem, bgAlpha)).Border(1, AlphaCol(sem, borderAlpha)).Label("连接与运行状态横幅")
	banner.Children(func() {
		if st.level == healthDisconnected {
			iconSize := float32(34)
			iconY := (h - iconSize) / 2
			ui.Box(c).Absolute().Left(14).Top(iconY).Width(iconSize).Height(iconSize).Radius(9).
				Background(AlphaCol(sem, 0.16)).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
				cx, cy := r.X+r.W/2, r.Y+r.H/2
				var ring ui.Path
				ring.Circle(cx, cy, 8)
				pc.StrokePath(&ring, 1.6, Col(sem))
				var mark ui.Path
				mark.MoveTo(cx, cy-4)
				mark.LineTo(cx, cy+1)
				pc.StrokePath(&mark, 1.7, Col(sem))
				var dot ui.Path
				dot.Circle(cx, cy+4.2, 1.05)
				pc.FillPath(&dot, Col(sem))
			})

			launchW := float32(94)
			reconnectW := float32(84)
			gap := float32(10)
			rightPad := float32(14)
			launchX := w - rightPad - launchW
			reconnectX := launchX - gap - reconnectW

			textX := float32(60)
			textMaxW := max(80, reconnectX-textX-14)
			titleInk := mix(sem, 0x000000, 0.30)
			detailInk := mix(sem, t.text, 0.45)
			if t.dark {
				titleInk = t.text
				detailInk = t.secondary
			}
			label60(c, st.title, textX, 11, 13, titleInk, 600, textMaxW).Clip().IgnoreInput(true)
			label60(c, st.detail, textX, 31, 12, detailInk, 400, textMaxW).Clip().IgnoreInput(true)

			reconnectText := "重新连接"
			if a.islandRecovering && a.islandRecoveryAction == "reconnect" {
				reconnectText = "连接中…"
			}
			launchText := "启动灵动岛"
			if a.islandRecovering && a.islandRecoveryAction == "launch" {
				launchText = "启动中…"
			}
			btnY := (h - 30) / 2
			reconnectBtn := Button60(c, t, "重新连接", reconnectX, btnY, reconnectW, 30, reconnectText, "", 1, !a.islandRecovering, a.reconnectIsland).
				Radius(8).Label("重新连接")
			if !t.dark && !a.islandRecovering {
				reconnectBtn.Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))
				if !reconnectBtn.Hovered() {
					reconnectBtn.Background(Col(t.surface))
				}
			}
			Button60(c, t, "启动灵动岛", launchX, btnY, launchW, 30, launchText, "", 0, !a.islandRecovering, a.launchIsland).
				Radius(8).Label("启动灵动岛")
			return
		}

		ui.Box(c).Absolute().Left(14).Top((h - 8) / 2).Width(8).Height(8).Radius(4).
			Background(Col(sem)).IgnoreInput(true)

		summary := st.title
		if st.detail != "" {
			summary += " · " + st.detail
		}

		gap := float32(8)
		rightPad := float32(10)
		if st.canRetry {
			detailsW := float32(78)
			logW := float32(78)
			retryW := float32(58)
			detailsX := w - rightPad - detailsW
			logX := detailsX - gap - logW
			retryX := logX - gap - retryW
			textMaxW := max(80, retryX-32-12)
			label60(c, summary, 30, (healthBannerHeight60-LineHeight(12))/2, 12, t.text, 500, textMaxW).Clip()

			Button60(c, t, "重试", retryX, (healthBannerHeight60-26)/2, retryW, 26, "重试", "", 0, true, a.retryTrippedHost).
				Radius(8).Label("重试")
			Button60(c, t, "打开日志", logX, (healthBannerHeight60-26)/2, logW, 26, "打开日志", "", 1, true, a.openHostLog).
				Radius(8).Label("打开日志")
			Button60(c, t, "查看详情", detailsX, (healthBannerHeight60-26)/2, detailsW, 26, "查看详情", "", 3, true, a.openErrorDrawer).
				Radius(8).Label("查看详情")
			return
		}

		actionLabel := "忽略"
		if st.lastError != "" {
			actionLabel = "清除"
		}
		clearW := float32(60)
		detailsW := float32(82)
		clearX := w - rightPad - clearW
		detailsX := clearX - gap - detailsW

		textMaxW := max(80, detailsX-32-12)
		label60(c, summary, 30, (h-LineHeight(12))/2, 12, t.text, 500, textMaxW).Clip()

		Button60(c, t, "查看详情", detailsX, (h-26)/2, detailsW, 26, "查看详情", "", 1, true, a.openErrorDrawer).
			Radius(8).Label("查看详情")
		Button60(c, t, actionLabel, clearX, (h-26)/2, clearW, 26, actionLabel, "", 3, true, a.dismissOrClearHealthBanner).
			Radius(8).Label(actionLabel)
	})
}

// errorDrawerView renders the persistent right-side error history drawer.
func (a *App) errorDrawerView(c *ui.Context, w, h float32) {
	if !a.errorDrawerOpen {
		return
	}
	t := theme60(&a.Palette)
	st := a.healthStatus60()
	sem := st.semanticColor(&t)

	ui.Overlay(c, func() {
		overlay := ui.Box(c).Key("error-drawer-overlay").Absolute().Left(0).Top(0).Width(w).Height(h).
			Modal().Role(ui.RoleDialog).Label("运行状态与错误记录")
		if overlay.OverlayShortcut(0, ui.KeyEscape) {
			a.closeErrorDrawer()
			c.AnimationFrame()
			return
		}
		overlay.Children(func() {
			drawerW := min(float32(430), max(float32(300), w*0.46))
			drawerX := w - drawerW

			backdrop := ui.ButtonBase(c).Absolute().Left(0).Top(0).Width(drawerX).Height(h).
				Background(AlphaCol(0x000000, 0.24)).Label("关闭错误抽屉")
			if backdrop.Clicked() {
				a.closeErrorDrawer()
			}

			panel := ui.Box(c).Key("error-drawer-panel").Absolute().Left(drawerX).Top(0).Width(drawerW).Height(h).
				Background(Col(t.surface)).Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)).
				Shadow(-8, 0, 28, 0, AlphaCol(0x000000, 0.22)).Clip()
			overlayMotion(c, &a.Palette, &backdrop, &panel)
			panel.Children(func() {
				// Header
				heading60(c, "运行状态与错误记录", 20, 20, 16, t.text, drawerW-100)
				Button60(c, &t, "关闭抽屉", drawerW-76, 16, 56, 28, "关闭", "", 3, true, a.closeErrorDrawer).
					Radius(8).Label("关闭抽屉")

				// Live health summary pill
				statusCardY := float32(58)
				statusCardH := float32(58)
				ui.Box(c).Absolute().Left(20).Top(statusCardY).Width(drawerW-40).Height(statusCardH).
					Radius(12).Background(AlphaCol(sem, 0.11)).Border(1, AlphaCol(sem, 0.30)).IgnoreInput(true)
				ui.Box(c).Absolute().Left(34).Top(statusCardY + 16).Width(8).Height(8).Radius(4).
					Background(Col(sem)).IgnoreInput(true)
				label60(c, st.label, 50, statusCardY+11, 13, t.text, 600, drawerW-90)
				detailText := st.detail
				if detailText == "" {
					detailText = "当前与灵动岛核心服务连接正常"
				}
				label60(c, detailText, 34, statusCardY+33, 12, t.secondary, 400, drawerW-68).Clip()

				// Toolbar
				barY := statusCardY + statusCardH + 14
				Button60(c, &t, "复制全部错误", 20, barY, 88, 30, "复制全部", "", 1, len(a.errorHistory) > 0, a.copyAllErrors).
					Radius(8).Label("复制全部")
				Button60(c, &t, "清空错误记录", 116, barY, 88, 30, "清空记录", "", 3, len(a.errorHistory) > 0 || st.lastError != "", a.clearErrorHistory).
					Radius(8).Label("清空记录")
				exportLabel := "导出诊断包"
				if a.diagnosticsExporting {
					exportLabel = "导出中…"
				}
				Button60(c, &t, "抽屉导出诊断包", drawerW-116, barY, 96, 30, exportLabel, "", 0, !a.diagnosticsExporting, a.exportDiagnosticsBundle).
					Radius(8).Label("导出诊断包")

				listTop := barY + 42
				listH := max(float32(80), h-listTop-16)
				if len(a.errorHistory) == 0 {
					centered60(c, "暂无错误记录", 20, listTop+24, drawerW-40, 28, 13, t.secondary, 400)
					return
				}

				const itemGap = float32(10)
				itemW := drawerW - 40
				totalH := float32(0)
				heights := make([]float32, len(a.errorHistory))
				for i, entry := range a.errorHistory {
					lines := max(1, (len([]rune(entry.Message))+24)/25)
					if lines > 5 {
						lines = 5
					}
					extra := float32(0)
					if entry.Detail != "" && entry.Detail != entry.Message && a.errorExpanded[entry.ID] {
						detLines := max(1, (len([]rune(entry.Detail))+34)/35)
						if detLines > 4 {
							detLines = 4
						}
						extra = float32(14 + detLines*16)
					}
					heights[i] = float32(46+lines*18) + extra
					totalH += heights[i] + itemGap
				}

				scroller := ui.Scroll(c).Key("error-drawer-list").Absolute().Left(20).Top(listTop).
					Width(itemW).Height(listH).Scrollbars(false).TrackScroll(&a.errorDrawerScroll)
				scroller.Children(func() {
					ui.Box(c).Width(itemW).Height(totalH).Children(func() {
						curY := float32(0)
						for i, entry := range a.errorHistory {
							cardH := heights[i]
							e := entry
							hasDetail := e.Detail != "" && e.Detail != e.Message
							expanded := hasDetail && a.errorExpanded[e.ID]
							card := ui.Box(c).Key(fmt.Sprintf("err-entry-%d", e.ID)).Absolute().
								Left(0).Top(curY).Width(itemW).Height(cardH).Radius(12).
								Background(Col(t.inset)).Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))
							card.Children(func() {
								headerRight := float32(150)
								if hasDetail {
									headerRight = 224
								}
								label60(c, e.Source, 12, 10, 12, t.orange, 600, max(60, itemW-headerRight)).Clip()
								timeX := itemW - 132
								if hasDetail {
									timeX = itemW - 208
									toggleText := "技术详情"
									if expanded {
										toggleText = "收起详情"
									}
									Button60(c, &t, fmt.Sprintf("技术详情 %d", e.ID), itemW-140, 7, 70, 24, toggleText, "", 3, true, func() {
										a.toggleErrorDetail(e.ID)
									}).Radius(6).Label(toggleText)
								}
								label60(c, e.Timestamp.Format("15:04:05"), timeX, 10, 11, t.muted, 400, 62)
								Button60(c, &t, fmt.Sprintf("复制错误 %d", e.ID), itemW-64, 7, 52, 24, "复制", "", 1, true, func() {
									a.copyErrorEntry(e)
								}).Radius(6).Label("复制")

								msgLines := max(1, (len([]rune(e.Message))+24)/25)
								if msgLines > 5 {
									msgLines = 5
								}
								msgH := float32(msgLines*18 + 4)
								msgBox := ui.Box(c).Absolute().Left(12).Top(34).Width(itemW - 24).Height(msgH).Clip()
								msgBox.Children(func() {
									ui.Text(c, e.Message).Font(UIFont).FontSize(12).FixedLineHeight(17).
										TextColor(Col(t.text)).FillWidth()
								})
								if expanded {
									detY := 34 + msgH + 4
									detH := max(float32(20), cardH-detY-8)
									detBox := ui.Box(c).Absolute().Left(12).Top(detY).Width(itemW - 24).Height(detH).
										Radius(8).Background(AlphaCol(t.muted, 0.12)).Clip()
									detBox.Children(func() {
										ui.Text(c, e.Detail).Font(UIFont).FontSize(11).FixedLineHeight(15).
											TextColor(Col(t.secondary)).FillWidth()
									})
								}
							})
							curY += cardH + itemGap
						}
					})
				})
			})
		})
	})
}
