package ui

import (
	"fmt"
	"strconv"

	"dotisle/settings/themes"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const healthCardH60 float32 = 340

func (a *App) health20Page(x, y, w float32) float32 {
	t := theme60(&a.Palette)
	const gap = themes.CardGap60
	if w >= 740 {
		colW := (w - gap) / 2
		a.healthWater60(&t, x, y, colW)
		a.healthStand60(&t, x+colW+gap, y, colW)
		return y + healthCardH60
	}
	a.healthWater60(&t, x, y, w)
	a.healthStand60(&t, x, y+healthCardH60+gap, w)
	return y + 2*healthCardH60 + gap
}

func (a *App) healthHead60(t *tokens60, x, y, w float32, id, icon, title, detail, label string, tone uint32, on bool) {
	card60(t, x, y, w, healthCardH60, themes.RadiusCard60)
	iconTile60(t, icon, x+themes.CardPad60, y+16, 38, tone)
	heading60(title, x+68, y+16, 15, t.text, w-140)
	label60(detail, x+68, y+38, 12, t.secondary, 400, w-140)
	toggle60(t, x+w-themes.CardPad60-36, y+23, on, func() {
		if !on && a.layout.DisabledModules[id] {
			delete(a.layout.DisabledModules, id)
			a.saveCenterLayout60()
		}
		a.retainDisabledPage60 = a.Page
		a.command("reminderPluginConfigure", map[string]any{"id": id, "enabled": !on})
	}).Label(label).Disabled(!a.Connected)
}

// healthChoice60 is one setting row; a value outside the presets stays readable.
func (a *App) healthChoice60(t *tokens60, x, y, w float32, title, unit string, value int, options []int, pick func(int)) {
	selected := -1
	labels := make([]string, len(options))
	for i, option := range options {
		labels[i] = strconv.Itoa(option)
		if option == value {
			selected = i
		}
	}
	const pad = themes.CardPad60
	segW := min(float32(260), w-2*pad-120)
	label60(title, x+pad, y+9, 13.5, t.text, 500, w-2*pad-segW-8)
	label60(fmt.Sprintf("%d %s", value, unit), x+pad, y+29, 12, t.secondary, 400, w-2*pad-segW-8)
	segmented60(t, labels, x+w-pad-segW, y+11, segW, 32, selected, func(i int) {
		if a.Connected {
			pick(options[i])
		}
	})
}

func healthValue60(values map[string]any, key string, fallback float64) int {
	if v, ok := stateFloat(values, key); ok && v > 0 {
		return int(v)
	}
	return int(fallback)
}

func (a *App) healthWater60(t *tokens60, x, y, w float32) {
	const pad = themes.CardPad60
	values, supported := a.reminderPluginMap60("hydration")
	today, _ := a.State["hydrationToday"].(map[string]any)
	drank, _ := stateFloat(today, "drankMl")
	minutes, goal, serving := healthValue60(values, "minutes", 60), healthValue60(values, "goalMl", 2000), healthValue60(values, "servingMl", 250)
	a.healthHead60(t, x, y, w, "hydration", "water", "喝水提醒", "只计算使用电脑的时间，离开时暂停。", "喝水定时提醒", t.water, values["enabled"] == true)

	top := y + 68
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+pad), s.Top(top), s.Width(w-2*pad), s.Height(98), s.Radius(themes.RadiusInset60), s.Background(Col(t.inset))).IgnoreInput(true)
	done := clampF64(drank/float64(goal), 0, 1)
	ring60(x+pad+14, top+11, 76, 8, done, t.water, t.control)
	centered60(fmt.Sprintf("%d%%", int(done*100)), x+pad+14, top+11, 76, 76, 16, t.text, 600)
	left := x + pad + 106
	heading60(fmt.Sprintf("今天喝了 %.0f 毫升", drank), left, top+12, 14, t.text, w-2*pad-118)
	rest := fmt.Sprintf("还差 %.0f 毫升", float64(goal)-drank)
	if drank >= float64(goal) {
		rest = "今天的目标已完成"
	}
	label60(rest, left, top+33, 12, t.secondary, 400, w-2*pad-118)
	text := fmt.Sprintf("喝了一杯 %d 毫升", serving)
	Button60(t, "记录喝水一杯", left, top+56, buttonW60(text, "plus"), 30, text, "plus", ButtonKindPrimary, a.Connected && supported, func() {
		a.command("hydrationRecord", nil)
	}).Label("记录喝水一杯")

	configure := func(change map[string]any) {
		change["id"] = "hydration"
		a.command("reminderPluginConfigure", change)
	}
	row := top + 106
	a.healthChoice60(t, x, row, w, "提醒间隔", "分钟", minutes, []int{30, 45, 60, 90}, func(v int) { configure(map[string]any{"minutes": v}) })
	rule60(t, x+pad, row+52, w-2*pad)
	a.healthChoice60(t, x, row+53, w, "每天目标", "毫升", goal, []int{1500, 2000, 2500, 3000}, func(v int) {
		configure(map[string]any{"goalMl": v, "servingMl": serving})
	})
	rule60(t, x+pad, row+105, w-2*pad)
	a.healthChoice60(t, x, row+106, w, "每杯容量", "毫升", serving, []int{200, 250, 330, 500}, func(v int) {
		configure(map[string]any{"goalMl": goal, "servingMl": v})
	})
}

func (a *App) healthStand60(t *tokens60, x, y, w float32) {
	const pad = themes.CardPad60
	values, supported := a.reminderPluginMap60("sedentary")
	minutes := healthValue60(values, "minutes", 45)
	a.healthHead60(t, x, y, w, "sedentary", "stand", "久坐提醒", "连续用电脑到时间后提醒，离开会重新计时。", "久坐定时提醒", t.focus, values["enabled"] == true)
	save := func(v int) { a.command("reminderPluginConfigure", map[string]any{"id": "sedentary", "minutes": v}) }

	row := y + 68
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+pad), s.Top(row), s.Width(w-2*pad), s.Height(72), s.Radius(themes.RadiusInset60), s.Background(Col(t.inset))).IgnoreInput(true)
	statusTitle := fmt.Sprintf("每 %d 分钟提醒起身", minutes)
	statusSub := "检测到离开键鼠或锁屏后自动重置计时"
	if values["enabled"] != true {
		statusTitle = "久坐提醒已关闭"
		statusSub = "打开右上角开关后即按设定间隔守护"
	}
	heading60(statusTitle, x+pad+16, row+14, 14.5, t.text, w-2*pad-32)
	label60(statusSub, x+pad+16, row+38, 12, t.secondary, 400, w-2*pad-32)

	row += 84
	a.healthChoice60(t, x, row, w, "提醒间隔", "分钟", minutes, []int{30, 45, 60, 90}, save)
	rule60(t, x+pad, row+54, w-2*pad)

	draft := &a.reminderFields[0]
	if native := strconv.Itoa(minutes); !draft.seeded || native != draft.lastNative {
		draft.text, draft.lastNative, draft.seeded = native, native, true
	}
	row += 55
	label60("自定义间隔", x+pad, row+9, 13.5, t.text, 500, w-2*pad-180)
	label60("1 到 1440 分钟", x+pad, row+29, 12, t.secondary, 400, w-2*pad-180)
	right := x + w - pad
	custom, valid := reminderMinutes(draft.text)
	Button60(t, "保存久坐间隔", right-60, row+11, 60, 32, "保存", "", ButtonKindSecondary, valid && custom != minutes && a.Connected && supported, func() { save(custom) }).Label("保存久坐间隔")
	ui.Box().Style(s.Position(s.Absolute), s.Left(right-148), s.Top(row+11), s.Width(80), s.Height(32), s.Radius(themes.RadiusControl60), s.Background(Col(t.inset)), s.BorderWidth(1), hairline60(t)).Children(func() {
		text := a.namedStringSignal("stand-minutes", draft.text)
		ui.Effect(func() {
			if v := text.Get(); v != draft.text {
				draft.text = v
				a.requestRebuild()
			}
		})
		ui.TextInputBase(text).MaxLength(4).Style(s.Position(s.Absolute), s.Left(10), s.Top(6), s.Width(60), s.Height(18), s.FixedLineHeight(18), s.Font(UIFont), s.FontSize(13),
			s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0)).Label("久坐分钟")
	})
}
