package ui

import (
	"dotisle/settings/i18n"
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
		title:      tr(i18n.KeyUiGestureTutorial7e2e6b9f),
		detail:     tr(i18n.KeyUiGestureTutorial565e4164),
		actionHint: tr(i18n.KeyUiGestureTutorialA7b3d2a8),
		proTip:     tr(i18n.KeyUiGestureTutorialFf0ad8d4),
	},
	"clickExpand": {
		title:      tr(i18n.KeyUiGestureTutorialE2d616f1),
		detail:     tr(i18n.KeyUiGestureTutorial9d1bee23),
		actionHint: tr(i18n.KeyUiGestureTutorial42188429),
		proTip:     tr(i18n.KeyUiGestureTutorialDeca2810),
	},
	"hoverExpand": {
		title:      tr(i18n.KeyUiGestureTutorial15cc87e7),
		detail:     tr(i18n.KeyUiGestureTutorial60f35902),
		actionHint: tr(i18n.KeyUiGestureTutorial36041c22),
		proTip:     tr(i18n.KeyUiGestureTutorial767d2e3e),
	},
	"move": {
		title:      tr(i18n.KeyUiGestureTutorialD72a65c6),
		detail:     tr(i18n.KeyUiGestureTutorial1ad931ee),
		actionHint: tr(i18n.KeyUiGestureTutorial1cd3c03c),
		proTip:     tr(i18n.KeyUiGestureTutorial78c45b75),
	},
	"clickCollapse": {
		title:      tr(i18n.KeyUiGestureTutorialA44c8d69),
		detail:     tr(i18n.KeyUiGestureTutorial5bdb1cad),
		actionHint: tr(i18n.KeyUiGestureTutorial28bc1b91),
		proTip:     tr(i18n.KeyUiGestureTutorial27462d2e),
	},
	"hoverCollapse": {
		title:      tr(i18n.KeyUiGestureTutorialBb1e5011),
		detail:     tr(i18n.KeyUiGestureTutorial3cf1de1e),
		actionHint: tr(i18n.KeyUiGestureTutorialA8cee8ce),
		proTip:     tr(i18n.KeyUiGestureTutorial4230db9c),
	},
	"swipe": {
		title:      tr(i18n.KeyUiGestureTutorial18f3a75e),
		detail:     tr(i18n.KeyUiGestureTutorialDbc72692),
		actionHint: tr(i18n.KeyUiGestureTutorialEf83dc25),
		proTip:     tr(i18n.KeyUiGestureTutorial18673e31),
	},
	"hide": {
		title:      tr(i18n.KeyUiGestureTutorial8755ac00),
		detail:     tr(i18n.KeyUiGestureTutorial16a7fc9d),
		actionHint: tr(i18n.KeyUiGestureTutorial00261e19),
		proTip:     tr(i18n.KeyUiGestureTutorial67293e51),
	},
	"recover": {
		title:      tr(i18n.KeyUiGestureTutorial1be47a07),
		detail:     tr(i18n.KeyUiGestureTutorialF9c0c9b1),
		actionHint: tr(i18n.KeyUiGestureTutorial7d28880b),
		proTip:     tr(i18n.KeyUiGestureTutorial22148b04),
	},
	"done": {
		title:      tr(i18n.KeyUiGestureTutorial1b16d15a),
		detail:     tr(i18n.KeyUiGestureTutorialAcb33a5d),
		actionHint: tr(i18n.KeyUiGestureTutorialBe5262c3),
		proTip:     tr(i18n.KeyUiGestureTutorial6316ddc7),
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
		t.error = tr(i18n.KeyUiGestureTutorial116817ad)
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
		t.error = tr(i18n.KeyUiGestureTutorial005616d7)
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
				t.error = tr(i18n.KeyUiGestureTutorial0a59d769)
			} else if reply["success"] != true {
				t.error = stateString(reply, tr(i18n.KeyUiCommandsC571e7e9), "message")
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
		t.error = tr(i18n.KeyUiGestureTutorial0c4e6bf5)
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
				title:      tr(i18n.KeyUiGestureTutorial1be47a07),
				detail:     tr(i18n.KeyUiGestureTutorialF9c0c9b1),
				actionHint: tr(i18n.KeyUiGestureTutorialC58d2bb6),
				proTip:     tr(i18n.KeyUiGestureTutorialE5db62c9),
			}
		default:
			copy = practiceCopy{
				title:      tr(i18n.KeyUiGestureTutorial90ead864),
				detail:     tr(i18n.KeyUiGestureTutorial5e0796a5),
				actionHint: tr(i18n.KeyUiGestureTutorial2d30f467),
				proTip:     tr(i18n.KeyUiGestureTutorialF1d11f40),
			}
		}
	}
	ui.Overlay(func() {
		back := ui.Box().Key("gesture-tutorial-overlay").Style(s.Position(s.Absolute), s.Width(s.Fill), s.Height(s.Fill), s.Background(AlphaCol(0, .36))).Modal().Role(ui.RoleDialog).Label(tr(i18n.KeyUiGestureTutorial9ea08fbc))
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
				heading := tr(i18n.KeyUiGestureTutorial26e37bc8)
				if t.mandatory && t.step == "" {
					heading = tr(i18n.KeyUiGestureTutorial75978911)
				}
				if t.step != "" && t.step != "done" {
					heading = fmt.Sprintf(tr(i18n.KeyUiGestureTutorial1dbcc496), t.index+1, t.total)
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
						label60(tr(i18n.KeyUiGestureTutorialA8b0e45c), 14, 10, 11.5, colors.blue, 600, pw-76)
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
						label60(tr(i18n.KeyUiGestureTutorialD89dc438), 14, 10, 11.5, colors.blue, 600, pw-76)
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
					label60(tr(i18n.KeyUiGestureTutorial73761625), 24, statusY, 12, colors.blue, 500, pw-48)
				} else if t.step == "" {
					label60(tr(i18n.KeyUiGestureTutorialBd457d73), 24, statusY, 12, colors.secondary, 400, pw-48)
				}

				rule60(&colors, 24, ph-72, pw-48)
				Button60(&colors, tr(i18n.KeyUiGestureTutorial3eb4f886), 24, ph-58, 112, 36, tr(i18n.KeyUiGestureTutorial3eb4f886), "", 3, !t.pending, func() { a.gesturePracticeAction("skip") })
				if t.step == "" || t.step == "done" {
					label, action := tr(i18n.KeyUiGestureTutorial5c007a10), "start"
					if t.step == "done" {
						label, action = tr(i18n.KeyUiGestureTutorial06b18f8b), "finish"
					}
					if t.pending {
						label = tr(i18n.KeyUiGestureTutorial3b392421)
					}
					Button60(&colors, label, pw-164, ph-58, 140, 36, label, "", 0, !t.pending && a.Connected, func() { a.gesturePracticeAction(action) })
				}
			})
		})
	})
}
