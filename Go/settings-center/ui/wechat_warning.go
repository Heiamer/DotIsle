package ui

import (
	"crypto/rand"
	"encoding/hex"
	"fmt"
	"time"

	"dotisle/settings/island"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const wechatHintsKey = "WeChatMessageHintsEnabled"
const wechatWarningDelay = 10 * time.Second

type wechatWarning struct {
	id       string
	deadline time.Time
	timer    *time.Timer
	armed    bool
	saving   bool
}

func (w *wechatWarning) remaining(now time.Time) int {
	if w.deadline.IsZero() {
		return int(wechatWarningDelay / time.Second)
	}
	return int((max(0, w.deadline.Sub(now)) + time.Second - 1) / time.Second)
}

func (a *App) openWechatWarning() {
	if a.wechatWarning != nil || !a.Connected || a.Win == nil {
		return
	}
	var nonce [16]byte
	if _, err := rand.Read(nonce[:]); err != nil {
		a.pushToast("无法打开微信提醒警告，请重试。")
		return
	}
	w := &wechatWarning{id: hex.EncodeToString(nonce[:])}
	a.wechatWarning = w
	a.Refresh()
	a.startAsync(func() {
		reply, err := island.Request("wechatWarningOpen", w.id)
		a.applyAsync(func() {
			if a.wechatWarning != w {
				a.revokeWechatWarning(w)
				return
			}
			if err != nil || reply["success"] != true {
				a.cancelWechatWarning()
				a.pushToast("无法启动确认倒计时，请重试。")
				return
			}
			w.armed = true
		})
	}, func(any) {
		if a.wechatWarning == w {
			a.cancelWechatWarning()
		}
		a.pushToast("启动确认倒计时时发生内部异常，请重试。")
	})
}

func (a *App) tickWechatWarning(w *wechatWarning) {
	if a.wechatWarning != w || w.remaining(time.Now()) == 0 {
		return
	}
	w.timer = time.AfterFunc(time.Second, func() {
		a.applyAsync(func() { a.tickWechatWarning(w) })
	})
}

func (a *App) revokeWechatWarning(w *wechatWarning) {
	a.startAsync(func() { _, _ = island.Request("wechatWarningCancel", w.id) })
}

func (a *App) cancelWechatWarning() {
	if w := a.wechatWarning; w != nil {
		a.wechatWarning = nil
		if w.timer != nil {
			w.timer.Stop()
		}
		if !w.saving {
			a.revokeWechatWarning(w)
		}
		a.Refresh()
	}
}

func (a *App) confirmWechatWarning(w *wechatWarning) {
	if a.wechatWarning != w || w.saving || !a.Connected || w.remaining(time.Now()) != 0 {
		return
	}
	w.saving = true
	a.Refresh()
	a.startAsync(func() {
		reply, err := island.Request("wechatWarningConfirm", w.id)
		a.applyAsync(func() {
			if a.wechatWarning == w {
				a.cancelWechatWarning()
			}
			if err != nil || reply["success"] != true {
				a.pushToast(stateString(reply, "未启用微信提醒，请重新打开警告后重试。", "message"))
				return
			}
			// 同步开启 IM 消息聚合器中的微信平台，确保无需重复开启两处开关
			_, cfgMap, _ := a.imAggregatorState()
			if !imBoolSetting(cfgMap, "wechat", false) {
				a.command("imConfigure", map[string]any{"wechat": true})
			}
			a.pushToast("微信提醒已启用（请留意账号风控风险）。")
		})
	}, func(any) {
		w.saving = false
		a.pushToast("确认微信提醒设置时发生内部异常，请重试。")
	})
}

func (a *App) wechatWarningView(width, height float32) {
	w, p := a.wechatWarning, &a.Palette
	if w.armed && w.deadline.IsZero() {
		// Count from the first dialog frame after the native timer has been armed.
		w.deadline = time.Now().Add(wechatWarningDelay)
		a.tickWechatWarning(w)
	}
	t := theme60(p)
	dw, dh := min(width-48, float32(520)), min(height-48, float32(316))
	open := true
	dismiss := func() {
		if !w.saving {
			a.cancelWechatWarning()
		}
	}
	dialogBaseCompat(&open, dismiss, func(backdrop, panel ui.Element) {
		backdrop.Style(style.Background(AlphaCol(0, .42)))
		panel.Style(style.Width(dw)).Style(style.Height(dh)).Label("微信提醒风险提示")
		modalSurface60(&panel, &t)
		panel.Children(func() {
			iconTile60(&t, "shield_alert", 24, 18, 36, t.orange)
			heading60("微信提醒风控风险提示", 70, 17, 17, t.text, dw-94)
			label60("开启前请仔细阅读以下安全说明", 70, 40, 12, t.secondary, 400, dw-94)
			rule60(&t, 0, 68, dw)

			ui.Box().Style(
				style.Position(style.Absolute), style.Left(24), style.Top(82), style.Width(dw-48), style.Height(154),
				style.Radius(12), style.Background(AlphaCol(t.orange, boolFloat(t.dark, 0.14, 0.08))),
				style.BorderWidth(1), style.BorderColor(AlphaCol(t.orange, 0.28)),
			).Children(func() {
				label60("开启微信消息提醒或正文读取可能触发账号风控、限制或封号风险。", 16, 14, 13.5, t.text, 600, dw-80)
				label60("• 此功能默认关闭，不注入进程、不读取微信数据库，请自行评估风险。", 16, 46, 12.5, t.secondary, 400, dw-80)
				label60("• 微信 4.0 最小化到托盘时仅支持闪烁提醒；非最小化时可识别正文。", 16, 76, 12.5, t.secondary, 400, dw-80)
				label60("• 请等待安全倒计时结束后再点击确认开启。", 16, 106, 12.5, t.secondary, 400, dw-80)
			})

			rule60(&t, 0, dh-60, dw)
			left := w.remaining(time.Now())
			label := "确认并启用"
			if left != 0 {
				label = fmt.Sprintf("请阅读（%d 秒）", left)
			} else if w.saving {
				label = "正在启用…"
			}
			Button60(&t, "取消启用微信提醒", dw-248, dh-46, 86, 34, "取消", "", ButtonKindSecondary, !w.saving, a.cancelWechatWarning).Label("取消启用微信提醒")
			Button60(&t, "确认并启用微信提醒", dw-152, dh-46, 128, 34, label, "", ButtonKindPrimary, left == 0 && !w.saving && a.Connected, func() { a.confirmWechatWarning(w) }).Label("确认并启用微信提醒")
		})
	})
	if !open && !w.saving {
		a.cancelWechatWarning()
	}
}
