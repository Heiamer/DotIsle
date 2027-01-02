// DotIsle 6.0 现代化「关于与更新」页面（纯色极简分层 + 连续进度轨 + 反馈直达）。
package ui

import (
	"fmt"
	"time"

	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

func aboutPhaseBadge(phase string) string {
	switch phase {
	case "checking":
		return "检测中"
	case "available":
		return "有更新"
	case "downloading":
		return "下载中"
	case "switching":
		return "切源中"
	case "verifying":
		return "校验中"
	case "ready":
		return "已就绪"
	case "applying", "restarting":
		return "安装中"
	case "completed":
		return "已完成"
	case "failed":
		return "异常"
	case "cancelled":
		return "已取消"
	case "skipped":
		return "已跳过"
	}
	return "就绪"
}

// aboutNeoSwissBody 以 DotIsle 6.0 统一现代视觉重构「关于与更新」，移除厚重黑底点阵块与杂乱虚点分割线。
func (a *App) aboutNeoSwissBody(p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	const pad float32 = themes.CardPad60
	const gap float32 = themes.CardGap60
	innerW := w - pad*2
	ix := x + pad

	version := normalVersion(stateString(a.State, stateString(a.State, "1.0.0", "version"), "bundleVersion"))
	u, _ := a.State["softwareUpdate"].(map[string]any)
	phase := leafStr(u["phase"], "idle")
	channel := stateString(a.State, "stable", "updateChannel")
	source := stateString(a.State, "gitcode", "updateSource")
	locked := updateChannelLocked(phase)

	progress := 0.0
	received, _ := stateFloat(u, "receivedBytes")
	total, _ := stateFloat(u, "totalBytes")
	if phase == "downloading" && total > 0 {
		progress = clampF64(received/total, 0, 1)
	} else if phase == "ready" || phase == "completed" {
		progress = 1.0
	}

	channelLabel := "正式版"
	if channel == "beta" {
		channelLabel = "测试版"
	}

	// ==================== 卡片 1：精炼品牌与版本 Hero 卡 ====================
	const heroH float32 = 104
	card60(&t, x, y, w, heroH, themes.RadiusCard60)
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(heroH)).Label("关于点屿品牌卡片").IgnoreInput(true)

	// 左侧圆角品牌徽标
	ui.Box().Style(
		style.Position(style.Absolute), style.Left(ix), style.Top(y+24), style.Width(56), style.Height(56),
		style.Radius(16), style.Background(Col(t.text)),
	).IgnoreInput(true).Children(func() {
		icon60("island", 12, 12, 32, t.surface)
	})

	textLeft := ix + 72
	heading60("点屿 DotIsle", textLeft, y+22, 20, t.text, 220)
	verBadge := "v" + version
	verW := badgeWidth60(verBadge)
	chip60(&t, verBadge, textLeft, y+54, verW, 22, t.blue, true)
	chW := badgeWidth60(channelLabel)
	chip60(&t, channelLabel, textLeft+verW+8, y+54, chW, 22, t.secondary, false)
	if w >= 620 {
		label60("Skia + Yoga 原生内核", textLeft+verW+chW+20, y+57, 12, t.muted, 400, 180)
	}

	// 右侧双操作按钮：本次更新 + 意见与反馈
	btnRight := x + w - pad
	if w >= 540 {
		Button60(&t, "about-feedback", btnRight-114, y+35, 114, 34, "意见与反馈", "mail", ButtonKindSecondary, true, func() {
			a.openFeedbackPage60()
		}).Label("打开意见与反馈")
		btnRight -= 124
	}
	Button60(&t, "about-notes", btnRight-106, y+35, 106, 34, "本次更新", "arrow_forward", ButtonKindSecondary, a.releaseVersion() != "", a.openInstalledNotes).Label("查看本版更新内容")
	y += heroH + gap

	// ==================== 卡片 2：软件更新状态卡 ====================
	activeWork := phase == "checking" || phase == "downloading" || phase == "switching" || phase == "verifying" || phase == "ready" || phase == "applying" || phase == "restarting"
	updateH := float32(94)
	if activeWork {
		updateH = 114
	}
	card60(&t, x, y, w, updateH, themes.RadiusCard60)

	tone := themes.ToneNeutral
	iconCol := t.blue
	switch phase {
	case "failed":
		tone, iconCol = themes.ToneCritical, t.red
	case "ready", "completed":
		tone, iconCol = themes.ToneSuccess, t.green
	case "available":
		tone, iconCol = themes.ToneAccent, t.blue
	}
	iconTile60(&t, "restart_alt", ix, y+24, 42, iconCol)
	heading60("软件更新", ix+56, y+18, 15.5, t.text, 92)
	Badge60(&t, tone, aboutPhaseBadge(phase), ix+136, y+18)

	status := leafUpdateStatus(phase)
	if phase == "idle" {
		status = channelLabel + "渠道 · 当前已是最新版本 v" + version
	}
	if v := leafStr(u["version"], ""); v != "" && phase != "idle" {
		status += " · v" + normalVersion(v)
	}
	message := leafStr(u["message"], "")
	if message == "" {
		message = "检查当前渠道是否有新版本"
	}
	if !a.Connected && phase == "idle" {
		message = "连接点屿主程序后即可检查更新"
	}
	if phase == "downloading" {
		message = fmt.Sprintf("已下载 %.1f MB", received/1048576)
		if total > 0 {
			message += fmt.Sprintf(" / %.1f MB（%.0f%%）", total/1048576, progress*100)
		}
	}
	infoW := max(float32(140), innerW-56-164)
	label60(status, ix+56, y+45, 13, t.text, 500, infoW).Style(style.Overflow(style.Clip))
	label60(message, ix+56, y+65, 12, t.secondary, 400, infoW).Style(style.Overflow(style.Clip))

	if activeWork {
		barCol := t.blue
		if phase == "ready" || phase == "completed" {
			barCol = t.green
		} else if phase == "failed" {
			barCol = t.red
		}
		frac := float32(progress)
		if phase == "checking" || phase == "switching" || phase == "verifying" || phase == "applying" || phase == "restarting" {
			frac = 0.35
		}
		ProgressBar60(&t, ix+56, y+92, innerW-56, 5, frac, barCol)
	}

	if label, cmd := leafUpdateAction(phase); cmd != "" {
		if cmd == "updateReview" && a.updateReviewLoading {
			label = "正在读取…"
		}
		by := y + 29
		if phase == "ready" {
			by = y + 16
		}
		Button60(&t, "about-"+cmd, x+w-pad-136, by, 136, 36, label, "", ButtonKindPrimary, a.Connected && !a.updateReviewLoading, func() {
			if cmd == "updateReview" {
				a.openUpdateReview()
			} else {
				a.command(cmd, nil)
			}
		}).Label("更新" + cmd)
	}
	if phase == "ready" {
		Button60(&t, "about-cancel", x+w-pad-136, y+58, 136, 30, "取消更新", "", ButtonKindSecondary, a.Connected, func() { a.command("updateCancel", nil) }).Label("取消就绪的更新")
	}
	y += updateH + gap

	// ==================== 卡片 3：更新偏好与体验（四行统一收敛，零碎卡片全合并） ====================
	const rowH float32 = themes.RowHeight56 + 6
	const card3H float32 = 46 + 4*rowH
	card60(&t, x, y, w, card3H, themes.RadiusCard60)
	cur := cardHead60(&t, "sliders", "更新偏好与体验", x, y, w)

	on := a.leafBool("AutoCheckUpdatesEnabled", true)
	label60("自动检查更新", ix, cur+11, 14, t.text, 500, innerW-88)
	label60("后台静默检查，下载和安装前始终由你确认", ix, cur+33, 12, t.secondary, 400, innerW-88)
	toggle60(&t, x+w-pad-36, cur+19, on, func() { a.pushNative("AutoCheckUpdatesEnabled", !on) }).Label("自动检查更新").AccessSelected(on)
	cur += rowH

	choice := func(title, detail, cmd, active string, options [2][2]string) {
		rule60(&t, ix, cur, innerW)
		if locked {
			detail = "更新结束或取消后可切换"
		}
		label60(title, ix, cur+11, 14, t.text, 500, innerW-220)
		label60(detail, ix, cur+33, 12, t.secondary, 400, innerW-220).Style(style.Overflow(style.Clip))
		for i, option := range options {
			option := option
			name := option[0]
			if cmd == "updateChannel" {
				name = title + name
			}
			selected := active == option[1]
			kind := ButtonKindInset
			if selected {
				kind = ButtonKindChipOn
			}
			Button60(&t, cmd+option[1], x+w-pad-188+float32(i)*98, cur+14, 90, 34, option[0], "", kind, !locked && a.Connected, func() {
				if !selected && !locked && a.Connected {
					a.command(cmd, option[1])
				}
			}).Label(name).AccessSelected(selected)
		}
		cur += rowH
	}
	choice("更新渠道", "测试版可提前体验新功能与界面优化", "updateChannel", channel, [2][2]string{{"正式版", "stable"}, {"测试版", "beta"}})
	choice("更新源", "优先使用所选镜像源，网络异常时自动切换", "updateSource", source, [2][2]string{{"GITCODE", "gitcode"}, {"GITHUB", "github"}})

	rule60(&t, ix, cur, innerW)
	label60("点屿开屏动画", ix, cur+11, 14, t.text, 500, innerW-170)
	label60("重播控制中心启动时的品牌签名开场动效", ix, cur+33, 12, t.secondary, 400, innerW-170)
	Button60(&t, "about-replay", x+w-pad-138, cur+14, 138, 34, "重播开屏动画", "play", ButtonKindSecondary, true, func() {
		a.signaturePending = true
		a.signatureStart = time.Time{}
		a.Refresh()
	})

	return y + card3H + gap
}
