package ui

import (
	"dotisle/settings/i18n"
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
	const pad, top, gap = float32(20), float32(16), themes.CardGap60
	x, y, w = x+pad, y+top, w-2*pad
	if w < 720 {
		a.focusSessionCard60(&t, x, y, w, 520)
		y += 520 + gap
		a.todoListCard60(&t, x, y, w, 480)
		return y + 480
	}
	const timerW float32 = 340
	h := max(float32(clipH)-2*top, 580)
	a.todoListCard60(&t, x, y, w-timerW-gap, h)
	a.focusSessionCard60(&t, x+w-timerW, y, timerW, h)
	return y + h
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
			return formatTimerTime(int64(focusUI.seconds)), tr(i18n.KeyWidgetCountdownTitle), 0
		}
		return fmt.Sprintf("%02d:00", focusUI.minutes), tr(i18n.KeyWidgetCountdownTitle), 0
	case 2:
		return "00:00", tr(i18n.KeyUiFocusSession60767f5e84), 0
	case 3:
		total := wfTotalMinutes(workflowUI.stages)
		subtitle = fmt.Sprintf(tr(i18n.KeyUiFocusSession602883a574), len(workflowUI.stages))
		if total >= 60 {
			return formatTimerTime(int64(total) * 60), subtitle, 0
		}
		return fmt.Sprintf("%02d:00", total), subtitle, 0
	}
	return fmt.Sprintf("%02d:00", focusUI.minutes), tr(i18n.KeyWidgetFocusPomoTitle), 0
}

func (a *App) focusSessionCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 0)
	top := cardHead60(t, "timer", tr(i18n.KeyWidgetFocusTitle), x, y, w)
	focusUI.mode = max(0, min(3, focusUI.mode))
	if focusUI.minutes <= 0 {
		focusUI.minutes = deckMinutes
	}
	timer, hasTimer := a.currentGoTimer60()
	status, tone := tr(i18n.KeyUiFocusSession60259d841c), themes.ToneNeutral
	if hasTimer {
		status = tr(i18n.KeyWidgetFocusPaused)
		if timer.Running {
			status, tone = tr(i18n.KeyUiFocusSession60C6fe0bd0), themes.ToneSuccess
		}
	}
	Badge60(t, tone, status, x+w-14-badgeWidth60(status), y+12)

	const pad float32 = 16
	left, inner := x+pad, w-2*pad
	segmented60(t, []string{tr(i18n.KeyWidgetFocusPomodoro), tr(i18n.KeyWidgetCountdownTitle), tr(i18n.KeyIslandTimerStopwatch), tr(i18n.KeyUiFocusSession6009d316b9)}, left, top+14, inner, 34, focusUI.mode, func(i int) {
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
	title, ink := tr(i18n.KeyUiFocusSession604df90459), t.secondary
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
			labels[i] = fmt.Sprintf(tr(i18n.KeyUiDailyWidgetsB76be406), m)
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
		presets("focus-pomo-min", tr(i18n.KeyUiFocusSession60E843a787), tr(i18n.KeyUiFocusSession60749d7652), []int{15, 25, 45})
	case 1:
		presets("focus-cd-min", tr(i18n.KeyUiFocusSession60Ffc46e65), tr(i18n.KeyUiFocusSession60C493338e), []int{5, 15, 30, 60})
	case 2:
		text := tr(i18n.KeyUiFocusSession60A9191ba5)
		canLap := hasTimer && timer.Mode == "stopwatch" && timer.Running
		if hasTimer && timer.Mode == "stopwatch" {
			text = fmt.Sprintf(tr(i18n.KeyUiFocusSession6008f5764c), len(timer.Laps))
		}
		label60(text, x, y+7, 13, t.secondary, 400, w-buttonW-gap)
		Button60(t, tr(i18n.KeyUiFocusSession606ce5cbe7), right, y, buttonW, h, tr(i18n.KeyIslandTimerLap), "", ButtonKindSecondary, canLap, func() { a.timerAction(timer.ID, "lap") })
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
		Button60(t, tr(i18n.KeyUiFocusSession607f95651e), x+w-2*56-gap, y, 56, h, tr(i18n.KeyUiFocusSession6006d0f38d), "", ButtonKindSecondary, true, func() { focusDialog.kind = fdTemplates })
		Button60(t, tr(i18n.KeyUiFocusSession60479aa88b), x+w-56, y, 56, h, tr(i18n.KeyIslandAiEdit), "", ButtonKindSecondary, true, func() {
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
	primary, action := [...]string{tr(i18n.KeyCommonActionStartFocus), tr(i18n.KeyUiFocusSession60F6b4ddfc), tr(i18n.KeyUiFocusSession608ea1ba60), tr(i18n.KeyUiFocusSession601e792616)}[focusUI.mode], "start"
	if hasTimer && !replacing {
		action = timer.primaryAction()
		if text := map[string]string{"pause": tr(i18n.KeyCommonActionPause), "resume": tr(i18n.KeyCommonActionResume), "next": tr(i18n.KeyUiDashboard8915da48), "restart": tr(i18n.KeyUiFocusSession60F17fc9b7)}[action]; text != "" {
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
	Button60(t, tr(i18n.KeyUiFocusSession6076b98808), x+w-endW, y, endW, h, tr(i18n.KeyUiFocusSession6076b98808), "", ButtonKindSecondary, hasTimer, func() { a.timerAction(timer.ID, "delete") })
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
	for i, item := range [2][2]string{{tr(i18n.KeyUiFocusSession60451f8c77), fmt.Sprintf(tr(i18n.KeyUiFocusSession601183dbfa), done)}, {tr(i18n.KeyUiFocusSession606ea76e38), compactDuration60(a.focusToday60())}} {
		left := x + float32(i)*half
		centered60(item[1], left, y+8, half, 20, 14, t.text, 600)
		centered60(item[0], left, y+28, half, 18, 12, t.muted, 400)
	}
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+half), s.Top(y+14), s.Width(1), s.Height(h-18), s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)
}
