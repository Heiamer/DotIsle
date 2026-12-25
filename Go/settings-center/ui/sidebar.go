package ui

import (
	"dotisle/settings/prefs"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
	"os"
	"path/filepath"
)

const navigationPanelW float32 = 272

var navigationPages = [...]struct {
	page int
	icon string
}{
	{PageHome, "home"}, {PageWidgets, "filter_none"}, {PageFocus, "timer"},
	{PageTodos, "checklist"}, {PageNotifications, "bell"}, {PagePlugins, "puzzle"}, {PageSettings, "settings"},
}

func sidebarIcon(name string, x, y, size float32, rgb uint32) {
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if svg := Symbol(name); svg != nil {
		ui.Icon(svg).Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(size), style.Height(size), style.FontSize(size), style.TextColor(Col(rgb)))
	}
}

func (a *App) loadCenterLayout() {
	if a.layoutLoaded {
		return
	}
	a.layoutLoaded = true
	layout, err := prefs.LoadCenterLayout(filepath.Join(a.Data, "center-layout.json"))
	if a.Shell60 && err == nil && layout.OverviewCards == nil && a.Data != "" {
		legacyPath := filepath.Join(a.Data, "center-overview.json")
		if _, statErr := os.Stat(legacyPath); statErr == nil {
			if previous, loadErr := prefs.LoadOverview(legacyPath); loadErr == nil {
				layout.OverviewCards = make([]string, 0, len(previous.Cards))
				for _, key := range previous.Cards {
					switch key {
					case "widget:calendar":
						key = "calendar"
					case "widget:screenTime":
						key = "usage"
					}
					layout.OverviewCards = append(layout.OverviewCards, key)
				}
			}
		}
	}
	a.layout = layout
	if layout.OverviewView == "scroll" {
		a.homeView60 = 1
	}
	if err != nil {
		a.pushToast("布局读取失败：" + err.Error())
	}
}

// Navigation is transient. Old saved expansion never takes space from the page.
func (a *App) ToggleNavigation() {
	a.navigationOpen = !a.navigationOpen
	if a.navigationOpen {
		a.cancelOverviewGesture()
		a.paletteOpen = false
	}
	a.requestRebuild()
}

func (a *App) navigation(w, h float32) {
	if !a.navigationOpen {
		return
	}
	ui.Overlay(func() {
		menu := ui.Box().Key("navigation-overlay").Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(w), style.Height(h)).Modal().Role(ui.RoleDialog).Label("页面导航")
		menu.OverlayShortcut(0, ui.KeyEscape, func() {
			a.navigationOpen = false
			a.requestRebuild()
		})
		menu.Children(func() {
			panelW := min(navigationPanelW, w)
			outside := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(panelW), style.Top(0), style.Width(w-panelW), style.Height(h), style.Background(style.Transparent)).Label("收起导航")
			outside.OnClick(func() {
				a.navigationOpen = false
				a.requestRebuild()
			})
			// 全高贴边建筑玻璃抽屉：几何严格契合 (0, 0, panelW, h) 且绝不扰动右侧页面像素；
			// 直接绘制高密度冰白/曜石霜膜，避免动画中抓取下层画面。
			panel := ui.Box().Key("navigation-panel").Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(panelW), style.Height(h), style.Radius(0), style.Overflow(style.Clip)).Label("侧边导航栏")
			progress := appTweenValue(panel, "entered", 0, 1, motionStandard, a.reducedMotion())
			// TODO(mygo 1.0): transforms are attributes in 1.0 (s.X, s.Y, s.Scale, s.Rotate…, or s.Pose(s.Transform{…})), animated with ui.Animate(…); ui.Transforms([]s.Transform{…}) composes them in the order given, as the calls did
			panel.Style(style.X(-24*(1-progress)), style.Y(0))
			p := a.Palette
			s := &p.Scheme
			t := theme60(&p)
			t.text = s.OnSurface
			reduced := opticalReduced(&p)
			if reduced {
				// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
				// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
				panel.Style(style.Background(Col(s.Surface))).Style(style.BorderWidth(1), style.BorderColor(Col(s.Outline)))
			} else {
				// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
				panel.Style(style.Background(opticalOverlayFill(&p)))
				if p.Dark {
					// TODO(mygo 1.0): .Shadow is an attribute now: put s.Shadow(s.BoxShadow{X, Y, Blur, Spread, Color}) in the element's Style, given a signal or a function of the state; an element's shadows, outer and inset, are one s.Shadow(first, more…), in their order
					panel.Style(style.Shadow(style.BoxShadow{X: 8, Y: 0, Blur: 28, Spread: -4, Color: AlphaCol(0x000000, 0.36)}))
				} else {
					// TODO(mygo 1.0): .Shadow is an attribute now: put s.Shadow(s.BoxShadow{X, Y, Blur, Spread, Color}) in the element's Style, given a signal or a function of the state; an element's shadows, outer and inset, are one s.Shadow(first, more…), in their order
					panel.Style(style.Shadow(style.BoxShadow{X: 8, Y: 0, Blur: 28, Spread: -4, Color: AlphaCol(0x1E293B, 0.10)}))
				}
			}
			panel.Children(func() {
				// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
				if !reduced {
					ui.Box().Style(style.Position(style.Absolute), style.Width(style.Fill), style.Height(style.Fill)).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
						sheen := AlphaCol(0xFFFFFF, 0.22)
						edge := AlphaCol(0x1E293B, 0.10)
						if p.Dark {
							sheen = AlphaCol(0xFFFFFF, 0.04)
							edge = AlphaCol(0xFFFFFF, 0.12)
						}
						pc.FillGradient(r, ui.LinearGradient{
							From:  sheen,
							To:    AlphaCol(0xFFFFFF, 0),
							Angle: 145,
						}, 0)
						pc.Line(r.X+r.W-0.5, r.Y, r.X+r.W-0.5, r.Y+r.H, 1, edge)
					})
				}
				Label("点屿", 20, 18, 20, s.OnSurface, true, panelW-76).IgnoreInput(true)
				Label("控制中心", 20, 46, 12, s.OnSurfaceVariant, false, panelW-76).IgnoreInput(true)
				IconButton(&p, "关闭导航", panelW-50, 18, 34, 34, "close", false, true, func() { a.navigationOpen = false })
				settingSeparator(&p, 18, 74, panelW-36)
				ui.ScrollView().Key("navigation-pages").Style(style.Position(style.Absolute), style.Left(10), style.Top(86), style.Width(panelW-20), style.Height(max(0, h-98))).Scrollbars(false).Children(func() {
					ui.Box().Style(style.Width(panelW-20), style.Height(float32(len(navigationPages))*43)).Children(func() {
						row := float32(0)
						for _, entry := range navigationPages {
							page := entry.page
							if !a.extensionEnabled(page) {
								continue
							}
							name := Pages[page]
							a.settingsNavItem(&t, "切换到"+name, name, entry.icon, panelW-20, row*43, a.Page == page, func() {
								if page == PageSettings {
									a.openSettings(TabRoot)
								} else {
									a.navigate(page)
								}
							})
							row++
						}
					})
				})
			})
		})
	})
}
