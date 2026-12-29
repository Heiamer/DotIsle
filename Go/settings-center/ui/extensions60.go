// 6.0 扩展模块页面：邮箱验证码登录与管理、喝水提醒、久坐提醒。
// 全部交互严格复用原生后端指令（mail/connectMail/VerificationCodeEnabled、
// reminderPluginConfigure、hydrationRecord）与 6.0 视觉规范。
package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"strconv"
)

// chipSelectRow60 is a row of equal chips with one choice.
func chipSelectRow60(t *tokens60, prefix string, labels []string, selected int, x, y, w, h float32, gap float32, onPick func(int)) {
	if len(labels) == 0 {
		return
	}
	cw := (w - gap*float32(len(labels)-1)) / float32(len(labels))
	for i, label := range labels {
		kind := ButtonKindInset
		if i == selected {
			kind = ButtonKindChipOn
		}
		Button60(t, prefix+"-"+strconv.Itoa(i), x+float32(i)*(cw+gap), y, cw, h, label, "", kind, true, func() {
			if onPick != nil {
				onPick(i)
			}
		}).AccessSelected(i == selected)
	}
}

// ---------------------------------------------------------------------------
// 邮箱验证码登录与管理（PageMail60）

// ---------------------------------------------------------------------------
// 喝水提醒（PageHydration60）

func (a *App) reminderPluginMap60(id string) (map[string]any, bool) {
	values, _ := a.State["reminderPlugins"].(map[string]any)
	val, ok := values[id].(map[string]any)
	return val, ok
}

func (a *App) hydrationHeader60(t *tokens60, right float32) {
	val, ok := a.reminderPluginMap60("hydration")
	serving, hasServ := stateFloat(val, "servingMl")
	if !hasServ || serving <= 0 {
		serving = 250
	}
	available := a.Connected && ok
	label := fmt.Sprintf(tr(i18n.KeyUiExtensions603300c658), int(serving))
	Button60(t, tr(i18n.KeyUiExtensions6054efc1f2), right-116, 10, 116, 32, label, "plus", 0, available, func() {
		a.command("hydrationRecord", nil)
	})
}
