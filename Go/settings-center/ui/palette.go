// Spotlight / Raycast 风格居中全局命令面板（Ctrl+K 快速跳转全站页面与功能）。
package ui

import (
	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

func pageDescription(page int) string {
	switch page {
	case PagePlugins:
		return "自由组合积木，扩展灵动岛、概览与桌面。"
	case PageWidgets:
		return "把时间、音乐与小事，轻轻放到桌面。"
	case PageFocus:
		return "选择一段时间，专心完成眼前的事。"
	case PageTodos:
		return "记录安排，按时提醒。"
	case PageNotifications:
		return "收拢每一条提醒，按自己的节奏查看。"
	case PageSettings:
		return "外观、灵动岛与日常偏好，一个地方就好。"
	}
	return ""
}

func navIcon(page int) string {
	switch page {
	case PageHome:
		return "home"
	case PageWidgets:
		return "folder"
	case PageFocus:
		return "timer"
	case PageTodos:
		return "checklist"
	case PageNotifications:
		return "volume_up"
	default:
		return "settings"
	}
}

func (a *App) togglePalette() {
	a.paletteOpen = !a.paletteOpen
	a.paletteQuery = ""
	a.paletteSelected = 0
	a.Refresh()
}

func (a *App) paletteMatches() []int {
	var matches []int
	for i := range Pages {
		if !a.extensionEnabled(i) {
			continue
		}
		if containsFold(a.palettePageName(i), a.paletteQuery) || containsFold(pageDescription(i), a.paletteQuery) {
			matches = append(matches, i)
		}
	}
	return matches
}

func (a *App) palettePageName(page int) string {
	if page == PageWidgets {
		return "桌面组件"
	}
	return Pages[page]
}

func (a *App) paletteView(w, h float32) {
	if !a.paletteOpen {
		ui.Shortcut(ui.Ctrl, ui.KeyK, func() {
			a.togglePalette()
			a.requestRebuild()
		})
		if !a.paletteOpen {
			return
		}
	}
	t := theme60(&a.Palette)
	ui.Overlay(func() {
		back := ui.Box().Key("search-overlay").Style(
			style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(w), style.Height(h),
			style.Background(AlphaCol(0, 0.36)),
		).Modal().Role(ui.RoleDialog).Label("搜索与跳转")
		closePalette := func() {
			a.paletteOpen = false
			a.requestRebuild()
		}
		back.OverlayShortcut(0, ui.KeyEscape, closePalette)
		back.OverlayShortcut(ui.Ctrl, ui.KeyK, closePalette)
		back.OnClick(closePalette)
		back.Children(func() {
			matches := a.paletteMatches()
			visibleRows := max(1, min(6, len(matches)))
			pw := min(float32(540), max(float32(320), w-40))
			const headH, rowH, footH float32 = 56, 48, 34
			ph := headH + 12 + float32(visibleRows)*rowH + footH
			px := (w - pw) / 2
			py := max(float32(52), min(float32(116), (h-ph)*0.24))

			panel := ui.Box().Key("search-card").Style(
				style.Position(style.Absolute), style.Left(px), style.Top(py), style.Width(pw), style.Height(ph),
			).Label("搜索卡片")
			modalSurface60(&panel, &t)
			popoverMotion(&a.Palette, &panel)
			panel.OnClick(func() {})
			panel.Children(func() {
				// 顶部搜索输入栏
				icon60("search", 18, 19, 18, t.blue).IgnoreInput(true)
				querySig := a.namedStringSignal("palette-query-60", a.paletteQuery)
				ui.TextInput(querySig).
					Placeholder("输入页面名称或关键词快速跳转…").
					OnChange(func() {
						v := querySig.Peek()
						if v != a.paletteQuery {
							a.paletteQuery = v
							a.paletteSelected = 0
							a.requestRebuild()
						}
					}).
					OnTextKey(func(k ui.TextKey) bool {
						if k.Mods != 0 {
							return false
						}
						a.paletteQuery = k.Text()
						current := a.paletteMatches()
						if len(current) == 0 {
							return false
						}
						switch k.Key {
						case ui.KeyDown:
							a.paletteSelected = (a.paletteSelected + 1) % len(current)
							a.requestRebuild()
						case ui.KeyUp:
							a.paletteSelected = (a.paletteSelected + len(current) - 1) % len(current)
							a.requestRebuild()
						case ui.KeyEnter:
							a.paletteOpen = false
							a.navigate(current[min(a.paletteSelected, len(current)-1)])
							a.requestRebuild()
						default:
							return false
						}
						return true
					}).Style(
					style.Position(style.Absolute), style.Left(46), style.Top(10), style.Width(pw-106), style.Height(36),
					style.Font(UIFont), style.FontSize(14.5), style.TextColor(Col(t.text)),
					style.Background(style.Transparent), style.BorderWidth(0), style.BorderColor(style.Transparent),
				).FocusRing(false).AutoFocus().Label("搜索内容")

				// 右侧 ESC 键帽徽章
				ui.Box().Style(
					style.Position(style.Absolute), style.Left(pw-52), style.Top(17), style.Width(36), style.Height(22),
					style.Radius(6), style.Background(Col(t.inset)), style.BorderWidth(1), hairline60(&t),
				).IgnoreInput(true).Children(func() {
					centered60("ESC", 0, 0, 36, 22, 10.5, t.muted, 600).IgnoreInput(true)
				})
				rule60(&t, 0, headH-1, pw)

				if len(matches) > 0 {
					a.paletteSelected = min(a.paletteSelected, len(matches)-1)
					back.OverlayShortcut(0, ui.KeyEnter, func() {
						a.paletteOpen = false
						a.navigate(matches[a.paletteSelected])
						a.requestRebuild()
					})
				}

				start := max(0, a.paletteSelected-5)
				end := min(len(matches), start+6)
				for index, page := range matches[start:end] {
					page := page
					name := a.palettePageName(page)
					desc := pageDescription(page)
					selected := index+start == a.paletteSelected
					ry := headH + 6 + float32(index)*rowH
					row := ui.ButtonBase().Key("search-"+name).Style(
						style.Position(style.Absolute), style.Left(8), style.Top(ry), style.Width(pw-16), style.Height(rowH-4),
						style.Radius(themes.RadiusControl60), style.Cursor(style.CursorPointer),
					).Label("搜索结果 " + name)
					if selected {
						row.Style(style.Background(activeFill60(&t)))
					} else {
						row.Style(style.Hover(style.Background(hoverFill60(&t))))
					}
					row.OnClick(func() {
						a.paletteOpen = false
						a.navigate(page)
						a.requestRebuild()
					})
					row.Children(func() {
						if selected {
							ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(10), style.Width(3), style.Height(rowH-24), style.Radius(1.5), style.Background(Col(t.blue))).IgnoreInput(true)
						}
						iconTile60(&t, navIcon(page), 10, 7, 30, boolColor(selected, t.blue, t.secondary))
						label60(name, 50, 5, 13.5, boolColor(selected, t.blue, t.text), boolWeight(selected, 600, 500), pw-120).IgnoreInput(true)
						if desc != "" {
							label60(desc, 50, 24, 11.5, t.muted, 400, pw-120).Style(style.Overflow(style.Clip)).IgnoreInput(true)
						}
						if selected {
							rightLabel60("↵ 跳转", pw-76, 13, 52, 11.5, t.blue, true).IgnoreInput(true)
						}
					})
				}
				if len(matches) == 0 {
					centered60("未找到相关页面", 0, headH+6, pw, rowH, 13, t.secondary, 400).IgnoreInput(true)
				}

				// 底部快捷键提示条
				rule60(&t, 0, ph-footH, pw)
				label60("↑ ↓ 选择   ·   Enter 立即跳转   ·   Esc 关闭", 18, ph-footH+9, 11.5, t.muted, 400, pw-36).IgnoreInput(true)
			})
		})
	})
}

// containsFold matches CJK and ASCII search terms.
func containsFold(s, sub string) bool {
	return sub == "" || containsStr(s, sub) || containsStr(lower(s), lower(sub))
}

func lower(s string) string {
	out := []byte(s)
	for i, b := range out {
		if b >= 'A' && b <= 'Z' {
			out[i] = b + 32
		}
	}
	return string(out)
}

func containsStr(s, sub string) bool {
	for i := 0; i+len(sub) <= len(s); i++ {
		if s[i:i+len(sub)] == sub {
			return true
		}
	}
	return false
}
