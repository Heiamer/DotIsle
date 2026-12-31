package ui

import (
	"fmt"
	"strings"

	"dotisle/settings/themes"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// focus20Page puts the list first and keeps the timer in view beside it.
func (a *App) focus20Page(x, y, w float32) float32 {
	a.usage60.observe(a.State, a.now60())
	t := theme60(&a.Palette)
	const pad, top, gap = themes.PageX60, themes.PageTop60, themes.CardGap60
	x, y, w = x+pad, y+top, w-2*pad
	if w < 720 {
		a.focusSessionCard60(&t, x, y, w, 520)
		y += 520 + gap
		a.todoListCard60(&t, x, y, w, 480)
		return a.todayDetails60(&t, x, y+480+gap, w)
	}
	timerW := min(float32(440), max(float32(340), w*.32))
	h := min(max(float32(clipH)-2*top-56, 560), 720)
	a.todoListCard60(&t, x, y, w-timerW-gap, h)
	a.focusSessionCard60(&t, x+w-timerW, y, timerW, h)
	return a.todayDetails60(&t, x, y+h+gap, w)
}

var focusModes60 = [...]string{"pomodoro", "countdown", "stopwatch", "workflow"}

func focusModeIndex60(mode string) int {
	for i, name := range focusModes60 {
		if name == mode {
			return i
		}
	}
	return 0
}

// focusFace60 is what the dial shows for the chosen mode or running timer.
func focusFace60(timer goTimer, hasTimer bool) (clock, subtitle string, fraction float64) {
	if hasTimer {
		return timer.clock(), timer.subtitle(), timer.progress()
	}
	switch focusUI.mode {
	case 1:
		if focusUI.seconds > 0 {
			return formatTimerTime(int64(focusUI.seconds)), "倒计时", 0
		}
		return fmt.Sprintf("%02d:00", focusUI.minutes), "倒计时", 0
	case 2:
		return "00:00", "正向计时，可分段计次", 0
	case 3:
		total := wfTotalMinutes(workflowUI.stages)
		subtitle = fmt.Sprintf("共 %d 个阶段", len(workflowUI.stages))
		if total >= 60 {
			return formatTimerTime(int64(total) * 60), subtitle, 0
		}
		return fmt.Sprintf("%02d:00", total), subtitle, 0
	}
	return fmt.Sprintf("%02d:00", focusUI.minutes), "番茄专注", 0
}

func (a *App) focusSessionCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 0)
	top := cardHead60(t, "timer", "专注计时", x, y, w)
	focusUI.mode = max(0, min(3, focusUI.mode))
	if focusUI.minutes <= 0 {
		focusUI.minutes = deckMinutes
	}
	timer, hasTimer := a.currentGoTimer60()
	status, tone := "等待开始", themes.ToneNeutral
	if hasTimer {
		status = "已暂停"
		if timer.Running {
			status, tone = "已同步到岛", themes.ToneSuccess
		}
	}
	Badge60(t, tone, status, x+w-14-badgeWidth60(status), y+12)

	const pad float32 = 16
	left, inner := x+pad, w-2*pad
	segmented60(t, []string{"番茄钟", "倒计时", "秒表", "流程"}, left, top+14, inner, 34, focusUI.mode, func(i int) {
		focusUI.mode = i
		if i == 0 && focusUI.minutes > 240 {
			focusUI.minutes = 25
		}
		if i < 2 {
			focusUI.seconds = focusUI.minutes * 60
		}
	})

	task, hasTask := a.focusTask60()
	if hasTimer {
		if linked, ok := a.todoByID60(timer.TodoID); ok {
			task, hasTask = linked, true
		} else if timer.Name != "" {
			task.Title, hasTask = timer.Name, true
		}
	}

	// The foot is anchored to the card's bottom; the dial takes what is left.
	statsY := y + h - 14 - 46
	actionY := statsY - 14 - 40
	taskY := actionY - 12 - 46
	optionY := taskY - 14 - 32
	dialTop := top + 14 + 34
	size := min(float32(212), optionY-dialTop-36, inner)
	dialX, dialY := x+(w-size)/2, dialTop+(optionY-dialTop-size)/2
	clock, subtitle, fraction := focusFace60(timer, hasTimer)
	ring60(dialX, dialY, size, 10, fraction, t.focus, t.inset)
	clockSize := float32(44)
	if len(clock) > 6 {
		clockSize = 34
	}
	centeredWeight60(clock, dialX, dialY+size/2-36, size, 54, clockSize, t.text, 600)
	centered60(subtitle, dialX, dialY+size/2+20, size, 20, 13, t.secondary, 400)

	a.focusOptions60(t, left, optionY, inner, timer, hasTimer)

	ui.Box().Style(s.Position(s.Absolute), s.Left(left), s.Top(taskY), s.Width(inner), s.Height(46), s.Radius(themes.RadiusControl60), s.Background(Col(t.inset))).IgnoreInput(true)
	icon60("target", left+14, taskY+15, 16, t.focus).IgnoreInput(true)
	title, ink := "点左侧任意待办，关联本次专注", t.secondary
	if hasTask {
		title, ink = task.Title, t.text
	}
	label60(title, left+40, taskY+14, 13, ink, 500, inner-52).Tooltip(title)

	a.focusActions60(t, left, actionY, inner, timer, hasTimer, task, hasTask)
	a.focusStats60(t, left, statsY, inner, 46)
}

// focusOptions60 is the row under the dial: presets, laps or the flow.
func (a *App) focusOptions60(t *tokens60, x, y, w float32, timer goTimer, hasTimer bool) {
	const h, buttonW, gap float32 = 32, 68, 8
	right := x + w - buttonW
	presets := func(key, more, moreText string, minutes []int) {
		labels, selected := make([]string, len(minutes)), -1
		for i, m := range minutes {
			labels[i] = fmt.Sprintf("%d分", m)
			if focusUI.minutes == m && (focusUI.seconds == 0 || focusUI.seconds == m*60) {
				selected = i
			}
		}
		chipSelectRow60(t, key, labels, selected, x, y, w-buttonW-gap, h, 6, func(i int) {
			focusUI.minutes = minutes[i]
			focusUI.seconds = minutes[i] * 60
			a.requestRebuild()
		})
		Button60(t, more, right, y, buttonW, h, moreText, "", ButtonKindSecondary, true, a.openTimerPrefs)
	}
	switch focusUI.mode {
	case 0:
		presets("focus-pomo-min", "番茄参数", "参数", []int{15, 25, 45})
	case 1:
		presets("focus-cd-min", "倒计时自定义", "自定义", []int{5, 15, 30, 60})
	case 2:
		text := "开始后可随时分段计次"
		canLap := hasTimer && timer.Mode == "stopwatch" && timer.Running
		if hasTimer && timer.Mode == "stopwatch" {
			text = fmt.Sprintf("已计次 %d 段", len(timer.Laps))
		}
		label60(text, x, y+7, 13, t.secondary, 400, w-buttonW-gap)
		Button60(t, "秒表计次", right, y, buttonW, h, "计次", "", ButtonKindSecondary, canLap, func() { a.timerAction(timer.ID, "lap") })
	case 3:
		parts := []string{}
		for i, stage := range workflowUI.stages {
			if i == 3 {
				parts = append(parts, "…")
				break
			}
			parts = append(parts, fmt.Sprintf("%s %d", stage.Name, stage.Minutes))
		}
		chain := strings.Join(parts, " → ")
		label60(chain, x, y+7, 12, t.secondary, 400, w-2*56-2*gap).Tooltip(chain)
		Button60(t, "流程模板", x+w-2*56-gap, y, 56, h, "模板", "", ButtonKindSecondary, true, func() { focusDialog.kind = fdTemplates })
		Button60(t, "流程编辑", x+w-56, y, 56, h, "编辑", "", ButtonKindSecondary, true, func() {
			if hasTimer && timer.Mode == "workflow" {
				a.openWorkflow60(&timer)
			} else {
				a.openWorkflow60(nil)
			}
		})
	}
}

func (a *App) focusActions60(t *tokens60, x, y, w float32, timer goTimer, hasTimer bool, task goTodo, hasTask bool) {
	// Starting another mode over a paused timer replaces it.
	replacing := hasTimer && !timer.Running && focusModeIndex60(timer.Mode) != focusUI.mode
	primary, action := [...]string{"开始专注", "开始倒计时", "开始秒表", "开始流程"}[focusUI.mode], "start"
	if hasTimer && !replacing {
		action = timer.primaryAction()
		if text := map[string]string{"pause": "暂停", "resume": "继续", "next": "下一阶段", "restart": "重新开始"}[action]; text != "" {
			primary = text
		}
	}
	const h, endW float32 = 40, 84
	Button60(t, primary, x, y, w-endW-8, h, primary, "", ButtonKindPrimary, true, func() {
		if hasTimer && !replacing {
			a.timerAction(timer.ID, action)
			return
		}
		if replacing {
			a.timerAction(timer.ID, "delete")
		}
		a.startFocus60(task, hasTask)
	})
	Button60(t, "结束", x+w-endW, y, endW, h, "结束", "", ButtonKindSecondary, hasTimer, func() { a.timerAction(timer.ID, "delete") })
}

func (a *App) startFocus60(task goTodo, hasTask bool) {
	if focusUI.mode == 3 {
		a.startWorkflow()
		return
	}
	payload := map[string]any{"mode": focusModes60[focusUI.mode]}
	if hasTask {
		payload["name"] = task.Title
		if focusUI.mode != 2 {
			payload["todoId"] = task.ID
		}
	}
	seconds := focusUI.seconds
	if seconds <= 0 {
		seconds = focusUI.minutes * 60
	}
	switch focusUI.mode {
	case 0:
		payload["duration"], payload["focus"] = seconds, seconds
		payload["rest"], payload["rounds"] = max(60, focusUI.rest), max(1, focusUI.rounds)
	case 1:
		payload["duration"] = max(60, seconds)
		if focusUI.seconds > 0 {
			payload["duration"] = focusUI.seconds
		}
	}
	a.sendTimerCreate(payload)
}

func (a *App) focusStats60(t *tokens60, x, y, w, h float32) {
	date, _ := a.todoNow()
	done := 0
	for _, todo := range a.todayTodos60() {
		if todoDone(todo, date) {
			done++
		}
	}
	rule60(t, x, y, w)
	half := w / 2
	for i, item := range [2][2]string{{"今日完成", fmt.Sprintf("%d 项", done)}, {"深度专注", compactDuration60(a.focusToday60())}} {
		left := x + float32(i)*half
		centered60(item[1], left, y+8, half, 20, 14, t.text, 600)
		centered60(item[0], left, y+28, half, 18, 12, t.muted, 400)
	}
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+half), s.Top(y+14), s.Width(1), s.Height(h-18), s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)
}
