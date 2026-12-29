package ui

import (
	"crypto/rand"
	"dotisle/settings/i18n"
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
		a.pushToast(tr(i18n.KeyUiWechatWarning43e359bc))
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
				a.pushToast(tr(i18n.KeyUiWechatWarning174d1041))
				return
			}
			w.armed = true
		})
	}, func(any) {
		if a.wechatWarning == w {
			a.cancelWechatWarning()
		}
		a.pushToast(tr(i18n.KeyUiWechatWarning3100c862))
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
				a.pushToast(stateString(reply, tr(i18n.KeyUiWechatWarningEb09cbef), "message"))
				return
			}
			// 同步开启 IM 消息聚合器中的微信平台，确保无需重复开启两处开关
			_, cfgMap, _ := a.imAggregatorState()
			if !imBoolSetting(cfgMap, "wechat", false) {
				a.command("imConfigure", map[string]any{"wechat": true})
			}
			a.pushToast(tr(i18n.KeyUiWechatWarning9633492c))
		})
	}, func(any) {
		w.saving = false
		a.pushToast(tr(i18n.KeyUiWechatWarning79a1a436))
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
		panel.Style(style.Width(dw)).Style(style.Height(dh)).Label(tr(i18n.KeyUiWechatWarning9066ded2))
		setupDialogStyle(&panel, p)
		panel.Children(func() {
			Label(tr(i18n.KeyUiWechatWarningE736fa6a), 28, 24, 22, s.OnSurface, true, dw-56)
			Label(tr(i18n.KeyUiWechatWarning125e3dfa), 28, 74, 14, s.OnSurface, true, dw-56)
			Label(tr(i18n.KeyUiWechatWarning3e36cad1), 28, 104, 14, s.OnSurfaceVariant, false, dw-56)
			Label(tr(i18n.KeyUiWechatWarningC59ed863), 28, 134, 14, s.OnSurfaceVariant, false, dw-56)
			Label(tr(i18n.KeyUiWechatWarning776b3f1a), 28, 164, 14, s.OnSurfaceVariant, false, dw-56)
			left := w.remaining(time.Now())
			label := tr(i18n.KeyUiWechatWarningD4f31fb0)
			if left != 0 {
				label = fmt.Sprintf(tr(i18n.KeyUiWechatWarningFfa53449), left)
			} else if w.saving {
				label = tr(i18n.KeyUiWechatWarning49f28ebe)
			}
			Button(p, tr(i18n.KeyUiVerificationDesign7271db2d), dw-265, dh-66, 96, 40, tr(i18n.KeyUiBackupPanel4d0b4688), "", true, !w.saving, a.cancelWechatWarning)
			Button(p, tr(i18n.KeyUiWechatWarning8548ac8c), dw-155, dh-66, 127, 40, label, "", false, left == 0 && !w.saving && a.Connected, func() { a.confirmWechatWarning(w) })
		})
	})
	if !open && !w.saving {
		a.cancelWechatWarning()
	}
}
