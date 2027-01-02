// DotIsle 6.0 意见与反馈中心：直达官方腾讯问卷（https://wj.qq.com/s2/29262924/kyy4/），
// 并内置面向开发者与 AI 排障的一键深度错误报告抓取器（自动脱敏、支持复制 Markdown / 导出 .md / 导出 .zip）。
package ui

import (
	"fmt"
	"net/url"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"

	"dotisle/settings/diagnostics"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const (
	tabFeedback60       uint8 = 14
	feedbackSurveyURL60       = "https://wj.qq.com/s2/29262924/kyy4/"
)

// feedbackURLValid60 校验问卷地址始终为安全 HTTPS 官方问卷链接。
func feedbackURLValid60(raw string) bool {
	u, err := url.Parse(raw)
	if err != nil || u.Scheme != "https" || u.Host != "wj.qq.com" || u.User != nil {
		return false
	}
	return strings.HasPrefix(u.EscapedPath(), "/s2/")
}

func findEdgeExecutable60() string {
	candidates := []string{
		filepath.Join(os.Getenv("ProgramFiles(x86)"), "Microsoft", "Edge", "Application", "msedge.exe"),
		filepath.Join(os.Getenv("ProgramFiles"), "Microsoft", "Edge", "Application", "msedge.exe"),
		filepath.Join(os.Getenv("LocalAppData"), "Microsoft", "Edge", "Application", "msedge.exe"),
	}
	for _, p := range candidates {
		if p != "" {
			if st, err := os.Stat(p); err == nil && !st.IsDir() {
				return p
			}
		}
	}
	if p, err := exec.LookPath("msedge.exe"); err == nil {
		return p
	}
	return ""
}

// launchFeedbackSurvey60 启动意见与反馈问卷：优先以精简独立问卷窗（Edge App 模式）打开，失败时回退默认浏览器。
func launchFeedbackSurvey60(preferAppWindow bool) error {
	if !feedbackURLValid60(feedbackSurveyURL60) {
		return fmt.Errorf("无效问卷链接")
	}
	if preferAppWindow && runtime.GOOS == "windows" {
		if edge := findEdgeExecutable60(); edge != "" {
			cmd := exec.Command(edge, "--app="+feedbackSurveyURL60, "--window-size=920,780")
			if err := cmd.Start(); err == nil {
				return nil
			}
		}
	}
	return quotaOpenLogin(feedbackSurveyURL60)
}

// feedbackEnvSummary60 生成脱敏运行环境摘要（零用户目录路径、零凭据），便于快速查看或粘贴。
func (a *App) feedbackEnvSummary60() string {
	ver := normalVersion(stateString(a.State, stateString(a.State, "6.0.3", "version"), "bundleVersion"))
	channel := stateString(a.State, "stable", "updateChannel")
	mat := materialSelectedValue60(a.settings(), "IslandMaterial", "LiquidGlass")
	dock := a.islandString("dockMode", "Top")
	cfg := a.persistentConfigSnapshot()
	pMode := persistentStr(cfg, "mode", "active_only")
	conn := "离线"
	if a.Connected {
		conn = "已连接"
	}
	return fmt.Sprintf("DotIsle v%s (%s) | 内核:%s | 材质:%s | 停靠:%s | 常驻:%s | OS:%s/%s",
		ver, channel, conn, mat, dock, pMode, runtime.GOOS, runtime.GOARCH)
}

// openFeedbackPage60 导航至「意见与反馈」页面，刷新一次最新诊断快照，并在真实窗口下自动唤起问卷窗口。
func (a *App) openFeedbackPage60() {
	a.cachedFeedbackReport60(true)
	a.openSettings(tabFeedback60)
	if a.Win != nil {
		if err := launchFeedbackSurvey60(true); err != nil {
			a.pushToast("问卷未能自动打开，请点击页面中的「立即填写问卷」")
		}
	}
}

// feedback60Body 渲染现代化 6.0「意见与反馈与一键错误报告」页面。
func (a *App) feedback60Body(p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	const pad float32 = themes.CardPad60
	const gap float32 = themes.CardGap60
	innerW := w - pad*2
	ix := x + pad

	// ==================== 卡片 1：腾讯问卷直达 Hero 卡 ====================
	const heroH float32 = 166
	card60(&t, x, y, w, heroH, themes.RadiusCard60)
	iconTile60(&t, "mail", ix, y+22, 48, t.blue)
	heading60("点屿意见与反馈问卷", ix+64, y+22, 18, t.text, innerW-80)
	label60("遇到 Bug、布局瑕疵或有新功能想法？填写下方官方问卷，直达开发者。", ix+64, y+48, 12.5, t.secondary, 400, innerW-80).Style(style.Overflow(style.Clip))

	urlBarY := y + 80
	ui.Box().Style(
		style.Position(style.Absolute), style.Left(ix), style.Top(urlBarY), style.Width(innerW), style.Height(34),
		style.Radius(themes.RadiusControl60), style.Background(Col(t.inset)), style.BorderWidth(1), hairline60(&t),
	).IgnoreInput(true).Children(func() {
		icon60("open_with", 10, 9, 15, t.blue).IgnoreInput(true)
		label60(feedbackSurveyURL60, 32, 8, 12.5, t.text, 500, innerW-48).Style(style.Overflow(style.Clip)).IgnoreInput(true)
	})

	btnY := y + 124
	Button60(&t, "feedback-open-app", ix, btnY, 146, 32, "立即填写问卷", "arrow_forward", ButtonKindPrimary, true, func() {
		if a.Win == nil {
			a.pushToast("已准备打开反馈问卷")
			return
		}
		if err := launchFeedbackSurvey60(true); err != nil {
			a.pushToast("打开问卷失败：" + err.Error())
		} else {
			a.pushToast("已打开点屿意见与反馈问卷")
		}
	}).Label("立即填写点屿反馈问卷")
	Button60(&t, "feedback-open-browser", ix+156, btnY, 132, 32, "在浏览器打开", "", ButtonKindSecondary, true, func() {
		if a.Win == nil {
			a.pushToast("已准备在浏览器打开问卷")
			return
		}
		if err := launchFeedbackSurvey60(false); err != nil {
			a.pushToast("无法启动默认浏览器：" + err.Error())
		}
	}).Label("在默认浏览器打开问卷")
	Button60(&t, "feedback-copy-url", ix+298, btnY, 118, 32, "复制问卷链接", "clipboard", ButtonKindSecondary, true, func() {
		if copyTextToClipboard(feedbackSurveyURL60) {
			a.pushToast("已复制问卷链接到剪贴板")
		} else {
			a.pushToast("复制失败，请手动复制上方链接")
		}
	}).Label("复制反馈问卷链接")
	y += heroH + gap

	// ==================== 卡片 2：一键错误报告（专为开发者与 AI 排障设计） ====================
	report, _ := a.cachedFeedbackReport60(false)
	critCount, warnCount := 0, 0
	for _, f := range report.Findings {
		switch f.Severity {
		case diagnostics.SeverityCritical:
			critCount++
		case diagnostics.SeverityWarn:
			warnCount++
		}
	}
	shownFindings := min(len(report.Findings), 3)
	previewRows := max(shownFindings, 1)
	previewH := float32(34 + previewRows*24 + 10)
	reportCardH := float32(114) + previewH + 50
	card60(&t, x, y, w, reportCardH, themes.RadiusCard60)

	heading60("一键错误报告（开发者 / AI 排障格式）", ix, y+16, 15, t.text, innerW-230)
	badgeText := "运行正常"
	badgeTone := themes.ToneSuccess
	if critCount > 0 {
		badgeText = fmt.Sprintf("%d 项严重异常", critCount)
		badgeTone = themes.ToneCritical
	} else if warnCount > 0 {
		badgeText = fmt.Sprintf("%d 项告警线索", warnCount)
		badgeTone = themes.ToneWarning
	}
	Badge60(&t, badgeTone, badgeText, ix+textWidth60("一键错误报告（开发者 / AI 排障格式）", 15)+10, y+16)

	Button60(&t, "feedback-refresh-report", x+w-pad-94, y+14, 94, 30, "刷新抓取", "restart_alt", ButtonKindSecondary, true, func() {
		rep, _ := a.cachedFeedbackReport60(true)
		a.pushToast(fmt.Sprintf("已重新抓取：%d 条线索 · %d 条轨迹", len(rep.Findings), len(rep.Breadcrumbs)))
		a.Refresh()
	}).Label("刷新错误报告抓取")

	label60("自动采集系统版本、多屏 DPI、DLL 完整性、子系统状态、操作轨迹、报错与脱敏日志，贴进问卷或发给 AI 即可直接定位。", ix, y+42, 12, t.secondary, 400, innerW).Style(style.Overflow(style.Clip))

	statsLine := fmt.Sprintf("编号 %s  ·  操作轨迹 %d 条  ·  错误事件 %d 条  ·  崩溃转储 %d 份  ·  日志 %d 份  ·  已自动脱敏",
		report.ReportID, len(report.Breadcrumbs), len(report.GoErrors)+len(report.NativeErrors), len(report.CrashDumps), len(report.LogTails))
	label60(statsLine, ix, y+64, 11.5, t.muted, 400, innerW).Style(style.Overflow(style.Clip))

	// 内嵌诊断预览盒：直观看见自动定位结论与源码线索，并确认零隐私泄露
	previewY := y + 88
	ui.Box().Style(
		style.Position(style.Absolute), style.Left(ix), style.Top(previewY), style.Width(innerW), style.Height(previewH),
		style.Radius(themes.RadiusInset60), style.Background(Col(t.inset)), style.BorderWidth(1), hairline60(&t),
	).IgnoreInput(true).Children(func() {
		label60("自动诊断："+report.Verdict, 12, 9, 12, t.text, 600, innerW-24).Style(style.Overflow(style.Clip)).IgnoreInput(true)
		if shownFindings == 0 {
			label60(a.feedbackEnvSummary60(), 12, 34, 11.5, t.secondary, 400, innerW-24).Style(style.Overflow(style.Clip)).IgnoreInput(true)
			return
		}
		for i := 0; i < shownFindings; i++ {
			f := report.Findings[i]
			ry := float32(34 + i*24)
			dotCol := t.blue
			if f.Severity == diagnostics.SeverityCritical {
				dotCol = t.red
			} else if f.Severity == diagnostics.SeverityWarn {
				dotCol = t.orange
			}
			ui.Box().Style(
				style.Position(style.Absolute), style.Left(12), style.Top(ry+6), style.Width(6), style.Height(6), style.Radius(3),
				style.Background(Col(dotCol)),
			).IgnoreInput(true)
			hint := ""
			if len(f.SourceHints) > 0 {
				hint = f.SourceHints[0]
			}
			hintW := float32(0)
			if hint != "" {
				hintW = min(float32(230), textWidth60(hint, 11)+12)
				rightLabel60(hint, innerW-12-hintW, ry+1, hintW, 11, t.muted, false).IgnoreInput(true)
			}
			line := fmt.Sprintf("[%s] %s — %s", f.Code, f.Title, f.Evidence)
			label60(line, 24, ry+1, 11.5, t.secondary, 400, max(120, innerW-36-hintW)).Style(style.Overflow(style.Clip)).IgnoreInput(true)
		}
	})

	actY := previewY + previewH + 14
	Button60(&t, "feedback-copy-report", ix, actY, 158, 32, "复制完整错误报告", "clipboard", ButtonKindPrimary, true, func() {
		rep, md := a.cachedFeedbackReport60(true)
		if copyTextToClipboard(md) {
			a.pushToast(fmt.Sprintf("已复制完整错误报告（%d 项线索，%.1f KB），可直接粘贴进问卷或发给 AI", len(rep.Findings), float64(len(md))/1024))
		} else {
			a.pushToast("无法写入剪贴板，请使用右侧「导出报告 (.md)」")
		}
	}).Label("复制完整错误报告")

	Button60(&t, "feedback-export-md", ix+168, actY, 134, 32, "导出报告 (.md)", "download", ButtonKindSecondary, true, func() {
		path, err := a.ExportAIErrorReportFile60()
		if err != nil {
			a.pushToast("导出报告失败：" + err.Error())
			return
		}
		if a.Win != nil {
			revealFileInExplorer60(path)
		}
		a.pushToast("已导出错误报告：" + filepath.Base(path))
	}).Label("导出错误报告文件")

	Button60(&t, "feedback-export-zip", ix+312, actY, 142, 32, "导出诊断包 (.zip)", "storage", ButtonKindSecondary, true, func() {
		path, err := a.ExportAIErrorBundleZIP60()
		if err != nil {
			a.pushToast("导出诊断包失败：" + err.Error())
			return
		}
		if a.Win != nil {
			revealFileInExplorer60(path)
		}
		a.pushToast("已导出完整诊断包：" + filepath.Base(path))
	}).Label("导出完整诊断包")

	y += reportCardH + gap

	// ==================== 卡片 3：反馈内容建议（单卡三列，简洁不啰嗦） ====================
	const guideH float32 = 108
	card60(&t, x, y, w, guideH, themes.RadiusCard60)
	cur := cardHead60(&t, "info", "提交这些信息能让我们修得更快", x, y, w)
	items := [3]struct {
		title, desc string
		tone        uint32
	}{
		{"问题与 Bug", "粘贴上方错误报告并附触发步骤", t.red},
		{"交互与视觉", "指出遮挡、卡顿或排版不顺手的具体界面", t.blue},
		{"功能许愿", "描述你的使用场景与期待的常驻/组件能力", t.green},
	}
	const colGap float32 = 12
	colW := (innerW - colGap*2) / 3
	for i, it := range items {
		cx := ix + float32(i)*(colW+colGap)
		ui.Box().Style(style.Position(style.Absolute), style.Left(cx), style.Top(cur+13), style.Width(7), style.Height(7), style.Radius(3.5), style.Background(Col(it.tone))).IgnoreInput(true)
		label60(it.title, cx+14, cur+8, 13, t.text, 600, colW-16).IgnoreInput(true)
		label60(it.desc, cx, cur+30, 11.5, t.secondary, 400, colW-4).Style(style.Overflow(style.Clip)).IgnoreInput(true)
	}
	return y + guideH + gap
}
