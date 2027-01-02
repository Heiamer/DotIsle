// DotIsle 6.0 意见与反馈中心：直达官方腾讯问卷（https://wj.qq.com/s2/29262924/kyy4/），
// 进入时自动以独立问卷窗或默认浏览器打开问卷，并支持一键复制脱敏诊断环境信息。
package ui

import (
	"fmt"
	"net/url"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"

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

// feedbackEnvSummary60 生成脱敏运行环境摘要（零用户目录路径、零凭据），便于粘贴进反馈问卷。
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

// openFeedbackPage60 导航至「意见与反馈」页面，并在真实窗口下直接唤起问卷窗口。
func (a *App) openFeedbackPage60() {
	a.openSettings(tabFeedback60)
	if a.Win != nil {
		if err := launchFeedbackSurvey60(true); err != nil {
			a.pushToast("问卷未能自动打开，请点击页面中的「立即填写问卷」")
		}
	}
}

// feedback60Body 渲染现代化 6.0「意见与反馈」页面。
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

	// 问卷地址展示条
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

	// ==================== 卡片 2：脱敏环境信息一键复制（方便贴入问卷定位问题） ====================
	const envH float32 = 104
	card60(&t, x, y, w, envH, themes.RadiusCard60)
	summary := a.feedbackEnvSummary60()
	heading60("附带本机环境摘要（已脱敏）", ix, y+16, 14.5, t.text, innerW-150)
	label60("仅包含版本、渲染材质与停靠形态，不含个人目录、账号或密钥。", ix, y+38, 12, t.secondary, 400, innerW-150).Style(style.Overflow(style.Clip))
	Button60(&t, "feedback-copy-env", x+w-pad-134, y+20, 134, 32, "复制环境信息", "clipboard", ButtonKindSecondary, true, func() {
		if copyTextToClipboard(summary) {
			a.pushToast("已复制脱敏环境信息，可直接粘贴到问卷中")
		} else {
			a.pushToast("无法写入剪贴板")
		}
	}).Label("复制脱敏环境信息")
	ui.Box().Style(
		style.Position(style.Absolute), style.Left(ix), style.Top(y+62), style.Width(innerW), style.Height(28),
		style.Radius(8), style.Background(Col(t.inset)),
	).IgnoreInput(true).Children(func() {
		label60(summary, 10, 5, 11.5, t.secondary, 400, innerW-20).Style(style.Overflow(style.Clip)).IgnoreInput(true)
	})
	y += envH + gap

	// ==================== 卡片 3：反馈内容建议（单卡三列，简洁不啰嗦） ====================
	const guideH float32 = 108
	card60(&t, x, y, w, guideH, themes.RadiusCard60)
	cur := cardHead60(&t, "info", "提交这些信息能让我们修得更快", x, y, w)
	items := [3]struct {
		title, desc string
		tone        uint32
	}{
		{"问题与 Bug", "说明触发步骤与缩放比例，方便复现", t.red},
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
