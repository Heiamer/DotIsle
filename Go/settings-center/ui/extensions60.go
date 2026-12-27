// 6.0 扩展模块页面：邮箱验证码登录与管理、喝水提醒、久坐提醒。
// 全部交互严格复用原生后端指令（mail/connectMail/VerificationCodeEnabled、
// reminderPluginConfigure、hydrationRecord）与 6.0 视觉规范。
package ui

import (
	"fmt"
	"strconv"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// chipSelectRow60 绘制一行 COUI 17 风格的快捷筛选/时长胶囊选项，选中态采用主色浅底与胶囊高亮。
func chipSelectRow60(t *tokens60, prefix string, labels []string, selected int, x, y, w, h float32, gap float32, onPick func(int)) {
	if len(labels) == 0 {
		return
	}
	cw := (w - gap*float32(len(labels)-1)) / float32(len(labels))
	const r float32 = 6
	for i, lbl := range labels {
		i := i
		bx := x + float32(i)*(cw+gap)
		on := i == selected
		btn := ui.ButtonBase().Key(prefix+"-"+strconv.Itoa(i)).Style(
			s.Position(s.Absolute), s.Left(bx), s.Top(y), s.Width(cw), s.Height(h), s.Radius(r), s.Cursor(s.CursorPointer),
			s.BorderWidth(1), s.BorderColor(Col(boolColor(on, t.blue, t.border))),
		).Label(lbl)
		if on {
			btn.Style(s.Background(Col(t.rowActive)))
		} else {
			btn.Style(
				s.Background(Col(t.inset)),
				s.Hover(s.Background(Col(mix(t.inset, t.text, 0.05)))),
			)
		}
		if onPick != nil {
			btn.OnClick(func() {
				onPick(i)
			})
		}
		ink := t.secondary
		weight := 400
		if on {
			ink = t.blue
			weight = 600
		}
		btn.Children(func() {
			centered60(lbl, 0, 0, cw, h, 12, ink, weight).IgnoreInput(true)
		})
	}
}

// ---------------------------------------------------------------------------
// 邮箱验证码登录与管理（PageMail60）

func (a *App) mailHeader60(t *tokens60, right float32) {
	label := "添加邮箱"
	if len(a.mail.accounts) > 0 {
		label = "管理账户"
	}
	Button60(t, "添加邮箱", right-112, 16, 112, 32, label, "plus", 0, true, func() {
		if len(a.mail.accounts) == 0 {
			a.mail.clearForm()
			a.mail.adding, a.mail.managing, a.mail.status = true, false, ""
		} else {
			a.mail.adding, a.mail.managing = false, true
		}
		a.mailOpen = true
		a.Refresh()
	})
}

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
	label := fmt.Sprintf("记录 +%dmL", int(serving))
	Button60(t, "顶部记录喝水", right-112, 6, 112, 28, label, "plus", 0, available, func() {
		a.command("hydrationRecord", nil)
	})
}
