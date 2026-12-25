package ui

import (
	"fmt"
	"strconv"
	"time"

	"dotisle/settings/island"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type gestureTutorial struct {
	id, step, error string
	index, total    int
	pending         bool
	observed        bool
	mandatory       bool
}

type practiceCopy struct {
	title, detail, actionHint, proTip string
}

var practicePrompts = map[string]practiceCopy{
	"": {
		title:      "在你的灵动岛上试一试",
		detail:     "欢迎使用点屿 DotIsle！接下来只需约 30 秒，直接在屏幕顶部的真实灵动岛上体验全部核心交互。练习期间会使用临时「练习卡片 A / B」，不会打断你当前的音乐、专注计时器或待办。",
		actionHint: "1. 点击 / 悬停展开与收起 · 2. 鼠标滚轮切换多活动卡片 · 3. 右键一键隐藏与蓝条恢复",
		proTip:     "进阶能力：按住胶囊沿屏幕左 / 顶 / 右边界拖动可吸附为侧边竖排歌词岛；也可在「灵动岛」设置中按需开启常驻微件或嵌入 Windows 任务栏。",
	},
	"clickExpand": {
		title:      "点击胶囊，展开卡片",
		detail:     "抬头看屏幕顶部中央的「练习卡片 A」，用鼠标左键点击它一下。展开成功后会自动进入下一步。",
		actionHint: "日常播歌时，收起态显示实时逐字歌词与进度，展开后可直接切歌、拖进度条、调节音量或切换多播放器来源。",
		proTip:     "提示：如果你更喜欢免点击展开，完成教程后可在「灵动岛 → 交互与提示」切换为「悬停展开」。",
	},
	"hoverExpand": {
		title:      "移到胶囊上，展开卡片",
		detail:     "把鼠标指针移到屏幕顶部的「练习卡片 A」上方并稍作停留（无需点击），展开成功后会自动进入下一步。",
		actionHint: "日常播歌、番茄钟或待办提醒时，轻扫顶部胶囊即可快速展开控制台查看完整信息。",
		proTip:     "提示：如需防误触，可随时在「灵动岛 → 交互与提示」改回「点击展开」。",
	},
	"move": {
		title:      "按住胶囊，沿屏边挪动灵动岛",
		detail:     "按住顶部「练习卡片 A」拖拽一小段距离再松手。练习结束后会自动还原到初始位置。",
		actionHint: "点屿支持沿当前显示器左 / 顶 / 右三边自由拖动定位。",
		proTip:     "进阶玩法：拖近屏幕左侧或右侧边缘（出现蓝框预览）松手，即可自动变形为 36dp 侧边竖排歌词岛；拖回顶边看到蓝框松手即可还原顶部。",
	},
	"clickCollapse": {
		title:      "点击卡片空白处，收起",
		detail:     "在刚才展开的「练习卡片 A」空白区域再点击一下，它会通过物理弹簧动画丝滑回弹为顶部胶囊。",
		actionHint: "点击灵动岛外的其他应用窗口时，展开的卡片也会保持轻量不抢焦点。",
		proTip:     "提示：侧边贴边模式与任务栏模式同样完整复用这套 120Hz 物理弹簧展开与收起动效。",
	},
	"hoverCollapse": {
		title:      "移开指针，收起卡片",
		detail:     "把鼠标指针移出展开的「练习卡片 A」区域，稍等片刻它就会自动回弹收起为胶囊。",
		actionHint: "内置三角防误收保持区，移向按钮时不会意外合拢。",
		proTip:     "提示：可在「灵动岛 → 交互与提示」自由调整悬停延迟与自动收起时间。",
	},
	"swipe": {
		title:      "滚动鼠标滚轮，切换活动",
		detail:     "把指针放在顶部「练习卡片 A」胶囊上，向上或向下滚动鼠标滚轮。看到它切换成「练习卡片 B」即完成本步！",
		actionHint: "当你同时运行音乐、番茄钟、待办或开启常驻模式时，在顶部或侧边胶囊上滚轮即可秒切不同活动。",
		proTip:     "提示：拖拽手势已专属留给「沿屏幕边界拖动吸附（顶边 ↔ 侧边竖排歌词岛）」，与滚轮切卡零冲突！",
	},
	"hide": {
		title:      "右键点击，暂时隐藏",
		detail:     "在顶部练习胶囊上点击鼠标右键，把它暂时收起。下一步会立刻带你把它找回来。",
		actionHint: "看剧或专注写文档不想被遮挡时，随时右键胶囊即可收起为极窄蓝色边条（展开态右键则打开快捷菜单）。",
		proTip:     "提示：全屏游戏或全屏视频下，点屿默认会自动隐藏防打扰，退出全屏即刻恢复。",
	},
	"recover": {
		title:      "从任务栏托盘找回点屿",
		detail:     "在任务栏右下角找到点屿图标（也可能在 ︿ 折叠区里），右键选择「显示 / 隐藏灵动岛」即可恢复。",
		actionHint: "未开启常驻模式时，没有播放歌曲或运行计时器也会自动静默隐藏，不占屏幕空间。",
		proTip:     "提示：通知弹窗（如 QQ 验证码与消息提醒）在侧边模式下也会恒定在屏幕顶部正中优雅弹出。",
	},
	"done": {
		title:      "实操完成，可以开始使用了",
		detail:     "恭喜你已掌握点屿 DotIsle 的全部核心交互！点击下方「完成教程」后将不再弹出本引导（除非清除数据或重装）。",
		actionHint: "上手推荐：① 拖向左右屏边体验侧边竖排双栏歌词 · ② 在「灵动岛」按需开启常驻监控微件或任务栏嵌入模式",
		proTip:     "日后如果想重新复习手势，随时可在「灵动岛 → 交互与提示 → 练习手势」再次启动本教程。",
	},
}

func (a *App) startGestureTutorial() {
	if a.gestureTutorial != nil {
		return
	}
	a.gestureTutorial = &gestureTutorial{id: strconv.FormatInt(time.Now().UnixNano(), 36)}
	a.navigationOpen, a.paletteOpen = false, false
}

func (a *App) forceGestureTutorial() {
	if a.leafBool("GesturePracticeSeen", false) {
		return
	}
	a.tutorialRequired = true
	a.startGestureTutorial()
	a.gestureTutorial.mandatory = true
}

func (t *gestureTutorial) applyPractice(raw any) {
	p, _ := raw.(map[string]any)
	if p == nil || p["id"] != t.id {
		return
	}
	step := stateString(p, "", "step")
	rawIndex, okIndex := stateFloat(p, "index")
	rawTotal, okTotal := stateFloat(p, "total")
	if !okIndex || !okTotal {
		return
	}
	index, total := int(rawIndex), int(rawTotal)
	if _, ok := practicePrompts[step]; !ok || step == "" || total < 1 || total > 7 || index < t.index || index > total || (step == "done") != (index == total) {
		return
	}
	t.step, t.index, t.total = step, index, total
}

func (a *App) syncGesturePractice(state map[string]any) {
	t := a.gestureTutorial
	if t == nil {
		return
	}
	if p, ok := state["gesturePractice"].(map[string]any); ok && p["id"] == t.id {
		t.applyPractice(p)
		t.observed = true
		a.Refresh()
	} else if t.observed && !t.pending {
		// A native timeout or desktop lock ended the temporary lesson.
		t.step, t.index, t.total, t.observed = "", 0, 0, false
		t.error = "练习已结束，灵动岛已恢复。可以重新开始。"
		a.Refresh()
	}
}

func (a *App) cancelGestureTutorial() {
	t := a.gestureTutorial
	if t == nil {
		return
	}
	a.gestureTutorial = nil
	if t.step != "" {
		a.command("gesturePractice", map[string]any{"action": "cancel", "id": t.id})
	}
}

func (a *App) gesturePracticeAction(action string) {
	t := a.gestureTutorial
	if t == nil || t.pending || (action == "finish" && t.step != "done") {
		return
	}
	if a.Win == nil || !a.Connected {
		t.error = "尚未连接到灵动岛，请稍后重试。"
		return
	}
	t.pending, t.error = true, ""
	a.startAsync(func() {
		reply, err := island.Request("gesturePractice", map[string]any{"action": action, "id": t.id})
		a.applyAsync(func() {
			if a.gestureTutorial != t {
				// The window can close while the native start is still on the pipe.
				if action == "start" && reply["success"] == true {
					a.startAsync(func() { _, _ = island.Request("gesturePractice", map[string]any{"action": "cancel", "id": t.id}) })
				}
				return
			}
			t.pending = false
			if err != nil {
				t.error = "未能连接灵动岛，请重试。"
			} else if reply["success"] != true {
				t.error = stateString(reply, "操作未成功，请重试。", "message")
			} else if action == "start" {
				t.applyPractice(reply["practice"])
			} else {
				a.tutorialRequired = false
				a.gestureTutorial = nil
			}
		})
	}, func(any) {
		if a.gestureTutorial != t {
			return
		}
		t.pending = false
		t.error = "手势练习操作发生内部异常，请重试。"
	})
}

func (a *App) gestureTutorialView(w, h float32) {
	t := a.gestureTutorial
	if t == nil {
		return
	}
	colors := theme60(&a.Palette)
	pw, ph := min(float32(620), w-32), min(float32(436), h-32)
	copy := practicePrompts[t.step]
	switch t.step {
	case "recover":
		switch a.leafString("HiddenDisplay", "Strip") {
		case "None":
			copy = practiceCopy{
				title:      "从任务栏托盘找回点屿",
				detail:     "在任务栏右下角找到点屿图标（也可能在 ︿ 折叠区里），右键选择「显示 / 隐藏灵动岛」即可恢复。",
				actionHint: "当前隐藏样式为「完全隐藏」，随时可通过托盘右键或快捷键找回。",
				proTip:     "提示：如果希望隐藏后一键点回，可在「灵动岛 → 交互与提示」将隐藏样式设为「蓝色边条」。",
			}
		default:
			copy = practiceCopy{
				title:      "点击顶部蓝色边条恢复",
				detail:     "抬头看屏幕顶部中央出现的蓝色细边条，用鼠标左键点击它，灵动岛就会通过物理弹簧动画丝滑还原！",
				actionHint: "在侧边模式下右键隐藏时，蓝色边条会停留在你隐藏前的同一侧边缘，绝不乱跑。",
				proTip:     "提示：也可以在任务栏右下角托盘图标上右键，随时控制灵动岛显示 / 隐藏或打开设置。",
			}
		}
	}
	ui.Overlay(func() {
		back := ui.Box().Key("gesture-tutorial-overlay").Style(s.Position(s.Absolute), s.Width(s.Fill), s.Height(s.Fill), s.Background(AlphaCol(0, .36))).Modal().Role(ui.RoleDialog).Label("灵动岛实操教程")
		if !t.mandatory {
			back.OverlayShortcut(0, ui.KeyEscape, func() {
				a.cancelGestureTutorial()
				a.requestRebuild()
			})
		}
		back.Children(func() {
			// TODO(mygo 1.0): .Left((w - pw) / 2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(max(float32(16), (h-ph)/2)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			panel := ui.Box().Style(s.Position(s.Absolute), s.Left((w-pw)/2), s.Top(max(float32(16), (h-ph)/2)), s.Width(pw), s.Height(ph))
			modalSurface60(&panel, &colors)
			panel.Children(func() {
				heading := "点屿 DotIsle · 灵动岛实操教程"
				if t.mandatory && t.step == "" {
					heading = "欢迎使用点屿 DotIsle · 首次新手引导（仅提示一次）"
				}
				if t.step != "" && t.step != "done" {
					heading = fmt.Sprintf("点屿实操教程 · 第 %d / %d 步", t.index+1, t.total)
				}
				label60(heading, 24, 22, 13, colors.blue, 600, pw-48)
				heading60(copy.title, 24, 52, 21, colors.text, pw-48)
				ui.Box().Style(s.Position(s.Absolute), s.Left(24), s.Top(88), s.Width(pw-48)).Children(func() {
					// TODO(mygo 1.0): .Font(textFamily60(copy.detail)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Font(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
					// TODO(mygo 1.0): .TextColor(Col(colors.secondary)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
					ui.Text(copy.detail).Style(s.Font(textFamily60(copy.detail)), s.FontSize(13), s.FixedLineHeight(20), s.TextColor(Col(colors.secondary)))
				})

				// 步骤进度条（实操进行中与完成态显示）
				cardTop := float32(158)
				// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
				if t.total > 0 {
					barWidth := (pw - 48 - float32(t.total-1)*6) / float32(t.total)
					for i := 0; i < t.total; i++ {
						ink := colors.control
						if i <= t.index {
							ink = colors.blue
						}
						// TODO(mygo 1.0): .Left(24 + float32(i)*(barWidth+6)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
						// TODO(mygo 1.0): .Width(barWidth) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
						// TODO(mygo 1.0): .Background(Col(ink)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
						ui.Box().Style(s.Position(s.Absolute), s.Left(24+float32(i)*(barWidth+6)), s.Top(154), s.Width(barWidth), s.Height(4), s.Radius(2), s.Background(Col(ink)))
					}
					cardTop = 170
				}

				// 卡片 1：核心操作要点
				// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
				if copy.actionHint != "" {
					// TODO(mygo 1.0): .Background(Col(colors.control)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
					ui.Box().Style(s.Position(s.Absolute), s.Left(24), s.Top(cardTop), s.Width(pw-48), s.Height(68), s.Radius(12), s.Background(Col(colors.control))).Children(func() {
						label60("操作要点", 14, 10, 11.5, colors.blue, 600, pw-76)
						ui.Box().Style(s.Position(s.Absolute), s.Left(14), s.Top(28), s.Width(pw-76)).Children(func() {
							// TODO(mygo 1.0): .Font(textFamily60(copy.actionHint)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Font(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
							// TODO(mygo 1.0): .TextColor(Col(colors.text)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
							ui.Text(copy.actionHint).Style(s.Font(textFamily60(copy.actionHint)), s.FontSize(12.5), s.FixedLineHeight(18), s.TextColor(Col(colors.text)))
						})
					})
					cardTop += 78
				}

				// 卡片 2：进阶技巧与功能提示
				// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
				if copy.proTip != "" {
					// TODO(mygo 1.0): .Background(AlphaCol(colors.blue, .08)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
					ui.Box().Style(s.Position(s.Absolute), s.Left(24), s.Top(cardTop), s.Width(pw-48), s.Height(68), s.Radius(12), s.Background(AlphaCol(colors.blue, .08))).Children(func() {
						label60("实用技巧", 14, 10, 11.5, colors.blue, 600, pw-76)
						ui.Box().Style(s.Position(s.Absolute), s.Left(14), s.Top(28), s.Width(pw-76)).Children(func() {
							// TODO(mygo 1.0): .Font(textFamily60(copy.proTip)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Font(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
							// TODO(mygo 1.0): .TextColor(Col(colors.secondary)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
							ui.Text(copy.proTip).Style(s.Font(textFamily60(copy.proTip)), s.FontSize(12.5), s.FixedLineHeight(18), s.TextColor(Col(colors.secondary)))
						})
					})
				}

				statusY := ph - 98
				if t.error != "" {
					label60(t.error, 24, statusY, 12, colors.red, 500, pw-48)
				} else if t.step != "" && t.step != "done" {
					label60("等待你在屏幕顶部的灵动岛上完成当前操作，完成后自动进入下一步…", 24, statusY, 12, colors.blue, 500, pw-48)
				} else if t.step == "" {
					label60("完成或跳过后将写入本机数据目录，日后启动与升级不再重复弹出。", 24, statusY, 12, colors.secondary, 400, pw-48)
				}

				rule60(&colors, 24, ph-72, pw-48)
				Button60(&colors, "跳过教程", 24, ph-58, 112, 36, "跳过教程", "", 3, !t.pending, func() { a.gesturePracticeAction("skip") })
				if t.step == "" || t.step == "done" {
					label, action := "开始练习", "start"
					if t.step == "done" {
						label, action = "完成教程", "finish"
					}
					if t.pending {
						label = "请稍候…"
					}
					Button60(&colors, label, pw-164, ph-58, 140, 36, label, "", 0, !t.pending && a.Connected, func() { a.gesturePracticeAction(action) })
				}
			})
		})
	})
}
