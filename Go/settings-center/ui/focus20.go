// DotIsle 2.0 × COUI 17 专注与待办页（彻底重做内部内容与排版）。
// 告别 1.0 左窄条 670px 硬挤布局，采用 COUI 17 水平宽幅专注 Hero 大卡 + 通栏待办清单卡 +
// 原概览拆入的「用机时长与日程日历」双列大卡。
package ui

import (
	"fmt"
	"strings"

	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// focus20Page 100% 全幅无缝双栏专注与待办工作台（左 61% 待办任务面板 + 1px 竖线 + 右 39% 专注计时控制台）。
func (a *App) focus20Page(x, y, w float32) float32 {
	a.usage60.observe(a.State, a.now60())
	t := theme60(&a.Palette)
	const cardH float32 = 600
	if w >= 780 {
		rightW := min(float32(416), max(float32(340), w*0.38))
		leftW := w - rightW
		a.todoListCard60(&t, x+16, y+14, leftW-32, cardH)
		a.focusSessionCard60(&t, x+leftW+16, y+14, rightW-32, cardH)
		ui.Box().Style(s.Position(s.Absolute), s.Left(x+leftW), s.Top(y), s.Width(1), s.Height(max(float32(clipH), cardH+28)), s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)
		return y + cardH + 20
	}
	if w >= 558 {
		cursor := a.focusHero20(&t, x+16, y+12, w-32) + 14
		return a.todoListCard60(&t, x+16, cursor, w-32, 460)
	}
	a.focusSessionCard60(&t, x+12, y+12, w-24, cardH)
	return a.todoListCard60(&t, x+12, y+cardH+24, w-24, 460)
}

// focusHero20 渲染 COUI 17 水平宽幅专注 Hero 大卡（左大圆环倒计时 + 右任务/模式时长/44dp 胶囊操作组）。
func (a *App) focusHero20(t *tokens60, x, y, w float32) float32 {
	const h float32 = 296
	card60(t, x, y, w, h, themes.RadiusCard60)

	focusUI.mode = max(0, min(3, focusUI.mode))
	if focusUI.minutes <= 0 {
		focusUI.minutes = deckMinutes
	}

	timer, hasTimer := a.currentGoTimer60()
	running := hasTimer && timer.Running
	statusColor := t.green
	statusText := "已同步到岛"
	if hasTimer && !running {
		statusColor = t.secondary
		statusText = "已暂停"
	} else if !hasTimer {
		statusColor = t.muted
		statusText = "等待开始"
	}

	// 顶行：COUI 17 胶囊 4 模式分段 + 右侧运行状态胶囊
	segW := min(float32(360), w-180)
	segmented60(t, []string{"番茄钟", "倒计时", "秒表", "流程"}, x+22, y+20, segW, 36, focusUI.mode, func(i int) {
		focusUI.mode = i
		switch i {
		case 0:
			if focusUI.minutes <= 0 || focusUI.minutes > 240 {
				focusUI.minutes = 25
			}
			focusUI.seconds = focusUI.minutes * 60
		case 1:
			if focusUI.minutes <= 0 {
				focusUI.minutes = 15
			}
			focusUI.seconds = focusUI.minutes * 60
		}
	})
	pillW := textWidth60(statusText, 12) + 28
	// TODO(mygo 1.0): .Left(x + w - 22 - pillW) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Background(AlphaCol(statusColor, t.spec.SemTagBgAlpha())) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+w-22-pillW), s.Top(y+24), s.Width(pillW), s.Height(28), s.Radius(14), s.Background(AlphaCol(statusColor, t.spec.SemTagBgAlpha()))).IgnoreInput(true).Children(func() {
		// TODO(mygo 1.0): .Background(Col(statusColor)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(10), s.Top(11), s.Width(6), s.Height(6), s.Radius(3), s.Background(Col(statusColor))).IgnoreInput(true)
		label60(statusText, 21, 6, 12, statusColor, 500, pillW-26).IgnoreInput(true)
	})

	// 左侧大圆环计时器
	task, hasTask := a.focusTask60()
	if hasTimer {
		if linked, ok := a.todoByID60(timer.TodoID); ok {
			task, hasTask = linked, true
		} else if timer.Name != "" {
			task.Title, hasTask = timer.Name, true
		}
	}
	clock := fmt.Sprintf("%02d:00", focusUI.minutes)
	subtitle := fmt.Sprintf("番茄专注 · %d 分钟", focusUI.minutes)
	fraction := 0.0
	switch focusUI.mode {
	case 1:
		mins := focusUI.minutes
		if focusUI.seconds > 0 {
			clock = formatTimerTime(int64(focusUI.seconds))
			mins = max(1, focusUI.seconds/60)
		} else {
			clock = fmt.Sprintf("%02d:00", mins)
		}
		subtitle = fmt.Sprintf("自由倒计时 · %d 分钟", mins)
	case 2:
		clock = "00:00"
		subtitle = "正向秒表 · 支持计次"
	case 3:
		totalMins := wfTotalMinutes(workflowUI.stages)
		clock = fmt.Sprintf("%02d:00", totalMins)
		if totalMins >= 60 {
			clock = formatTimerTime(int64(totalMins) * 60)
		}
		subtitle = fmt.Sprintf("工作流 · 共 %d 个阶段", len(workflowUI.stages))
	}
	if hasTimer {
		clock = timer.clock()
		fraction = timer.progress()
		subtitle = timer.subtitle()
	}

	const ringSize float32 = 192
	ringX := x + 36
	ringY := y + 78
	a.focusRing60(t, ringX, ringY, ringSize, fraction)
	centeredWeight60(clock, ringX, ringY+ringSize/2-38, ringSize, 52, 42, t.text, 600)
	centered60(subtitle, ringX, ringY+ringSize/2+14, ringSize, 20, 12, t.secondary, 400)

	// 右侧控制区（关联任务 + 模式快捷时长 + 主次胶囊按钮 + 今日统计）
	rx := ringX + ringSize + 40
	rw := max(240, x+w-24-rx)

	// 当前关联任务槽
	// TODO(mygo 1.0): .Left(rx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Width(rw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(rx), s.Top(y+78), s.Width(rw), s.Height(56), s.Radius(themes.RadiusInset60), s.Background(Col(t.inset))).IgnoreInput(true)
	label60("当前关联任务", rx+16, y+87, 12, t.muted, 500, rw-32)
	if hasTask {
		label60(task.Title, rx+16, y+107, 14, t.text, 500, rw-32).Style(s.Overflow(s.Clip))
	} else {
		label60("在右侧待办清单点击任意任务即可关联本次专注", rx+16, y+107, 13, t.secondary, 400, rw-32).Style(s.Overflow(s.Clip))
	}

	// 模式快捷时长 / 流程编辑条
	barY := y + 148
	switch focusUI.mode {
	case 0:
		presets := []int{15, 25, 45}
		sel := -1
		for i, m := range presets {
			if focusUI.minutes == m && (focusUI.seconds == 0 || focusUI.seconds == m*60) {
				sel = i
			}
		}
		chipSelectRow60(t, "focus-pomo-min", []string{"15 分", "25 分", "45 分"}, sel, rx, barY, rw-86, 32, 8, func(i int) {
			focusUI.minutes = presets[i]
			focusUI.seconds = presets[i] * 60
		})
		Button60(t, "番茄参数", rx+rw-78, barY, 78, 32, "参数", "", 1, true, a.openTimerPrefs)
	case 1:
		presets := []int{5, 15, 30, 60}
		sel := -1
		for i, m := range presets {
			if focusUI.minutes == m && (focusUI.seconds == 0 || focusUI.seconds == m*60) {
				sel = i
			}
		}
		chipSelectRow60(t, "focus-cd-min", []string{"5 分", "15 分", "30 分", "60 分"}, sel, rx, barY, rw-86, 32, 8, func(i int) {
			focusUI.minutes = presets[i]
			focusUI.seconds = presets[i] * 60
		})
		Button60(t, "倒计时自定义", rx+rw-78, barY, 78, 32, "自定义", "", 1, true, a.openTimerPrefs)
	case 2:
		lapInfo := "点击开始正向计时，随时分段计次"
		canLap := hasTimer && timer.Mode == "stopwatch" && timer.Running
		if hasTimer && timer.Mode == "stopwatch" {
			lapInfo = fmt.Sprintf("当前已计次 %d 段", len(timer.Laps))
		}
		label60(lapInfo, rx+4, barY+8, 13, t.secondary, 400, rw-96)
		Button60(t, "秒表计次", rx+rw-84, barY, 84, 32, "计次", "", 1, canLap, func() {
			if canLap {
				a.timerAction(timer.ID, "lap")
			}
		})
	case 3:
		parts := make([]string, 0, min(3, len(workflowUI.stages)))
		for i := 0; i < min(3, len(workflowUI.stages)); i++ {
			parts = append(parts, fmt.Sprintf("%s%dm", workflowUI.stages[i].Name, workflowUI.stages[i].Minutes))
		}
		chain := strings.Join(parts, " → ")
		if len(workflowUI.stages) > 3 {
			chain += "…"
		}
		label60(chain, rx+4, barY+8, 13, t.secondary, 400, rw-150).Style(s.Overflow(s.Clip))
		Button60(t, "流程模板", rx+rw-140, barY, 64, 32, "模板", "", 1, true, func() {
			focusDialog.kind = fdTemplates
		})
		Button60(t, "流程编辑", rx+rw-68, barY, 68, 32, "编辑", "", 1, true, func() {
			if hasTimer && timer.Mode == "workflow" {
				a.openWorkflow60(&timer)
			} else {
				a.openWorkflow60(nil)
			}
		})
	}

	// 44dp 饱满胶囊主按钮 + 结束按钮
	modeOf := func(m string) int {
		switch m {
		case "pomodoro":
			return 0
		case "countdown":
			return 1
		case "stopwatch":
			return 2
		case "workflow":
			return 3
		default:
			return 0
		}
	}
	replacingPaused := hasTimer && !timer.Running && modeOf(timer.Mode) != focusUI.mode
	primary := []string{"开始专注", "开始倒计时", "开始秒表", "开始流程"}[focusUI.mode]
	action := "start"
	if hasTimer && !replacingPaused {
		action = timer.primaryAction()
		switch action {
		case "pause":
			primary = "暂停"
		case "resume":
			primary = "继续"
		case "next":
			primary = "下一阶段"
		case "restart":
			primary = "重新开始"
		}
	}
	btnY := y + 194
	mainW := rw - 104 - 12
	Button60(t, primary, rx, btnY, mainW, 44, primary, "", 0, true, func() {
		if !hasTimer || replacingPaused {
			if replacingPaused {
				a.timerAction(timer.ID, "delete")
			}
			switch focusUI.mode {
			case 0:
				secs := focusUI.seconds
				if secs <= 0 {
					secs = focusUI.minutes * 60
				}
				payload := map[string]any{"mode": "pomodoro", "duration": secs, "focus": secs, "rest": max(60, focusUI.rest), "rounds": max(1, focusUI.rounds)}
				if hasTask {
					payload["name"] = task.Title
					payload["todoId"] = task.ID
				}
				a.sendTimerCreate(payload)
			case 1:
				secs := focusUI.seconds
				if secs <= 0 {
					secs = max(60, focusUI.minutes*60)
				}
				payload := map[string]any{"mode": "countdown", "duration": secs}
				if hasTask {
					payload["name"] = task.Title
					payload["todoId"] = task.ID
				}
				a.sendTimerCreate(payload)
			case 2:
				payload := map[string]any{"mode": "stopwatch"}
				if hasTask {
					payload["name"] = task.Title
				}
				a.sendTimerCreate(payload)
			case 3:
				a.startWorkflow()
			}
			return
		}
		a.timerAction(timer.ID, action)
	})
	Button60(t, "结束", rx+rw-104, btnY, 104, 44, "结束", "", 1, hasTimer, func() {
		if !hasTimer {
			return
		}
		a.timerAction(timer.ID, "delete")
	})

	// 底部今日数据胶囊
	a.focusStatsCard60(t, rx, y+248, rw, 34)
	return y + h
}
