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
	s := &p.Scheme
	dw, dh := min(width-48, float32(552)), min(height-48, float32(304))
	open := true
	dismiss := func() {
		if !w.saving {
			a.cancelWechatWarning()
		}
	}
	// TODO(mygo 1.0): ui.DialogBase takes a signal in 1.0, not a pointer: keep open in a *ui.Signal and pass it
	dialogBaseCompat(&open, dismiss, func(backdrop, panel ui.Element) {
		// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
		backdrop.Style(style.Background(AlphaCol(0, .36)))
		// TODO(mygo 1.0): .Height is an attribute now: put s.Height(…) in the element's Style, given a signal or a function of the state
		// TODO(mygo 1.0): .Width is an attribute now: put s.Width(…) in the element's Style, given a signal or a function of the state
		panel.Style(style.Width(dw)).Style(style.Height(dh)).Label("微信提醒风险提示")
		setupDialogStyle(&panel, p)
		panel.Children(func() {
			Label("微信提醒风控风险提示", 28, 24, 22, s.OnSurface, true, dw-56)
			Label("开启微信消息提醒或正文读取可能触发账号风控、限制或封号风险。", 28, 74, 14, s.OnSurface, true, dw-56)
			Label("此功能默认关闭，不注入进程、不读取微信数据库，请自行评估风险。", 28, 104, 14, s.OnSurfaceVariant, false, dw-56)
			Label("微信 4.0 最小化到托盘时仅支持闪烁提醒；保持窗口非最小化可识别正文。", 28, 134, 14, s.OnSurfaceVariant, false, dw-56)
			Label("请仔细阅读以上提示，等待倒计时结束后再确认开启。", 28, 164, 14, s.OnSurfaceVariant, false, dw-56)
			left := w.remaining(time.Now())
			label := "确认并启用"
			if left != 0 {
				label = fmt.Sprintf("请阅读（%d 秒）", left)
			} else if w.saving {
				label = "正在启用…"
			}
			Button(p, "取消启用微信提醒", dw-265, dh-66, 96, 40, "取消", "", true, !w.saving, a.cancelWechatWarning)
			Button(p, "确认并启用微信提醒", dw-155, dh-66, 127, 40, label, "", false, left == 0 && !w.saving && a.Connected, func() { a.confirmWechatWarning(w) })
		})
	})
	if !open && !w.saving {
		a.cancelWechatWarning()
	}
}
