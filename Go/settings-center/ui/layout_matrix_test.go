package ui

import (
	"fmt"
	"testing"

	"dotisle/settings/i18n"
	"github.com/egoist/mygo/ui"
)

type matrixViewport struct {
	name string
	w, h int
}

var geometryMatrixViewports = []matrixViewport{
	{name: "standard-1180x760", w: WindowW60, h: WindowH60},
	{name: "narrow-520x760", w: 520, h: WindowH60},
}

type matrixScale struct {
	name  string
	scale float32
}

var geometryMatrixScales = []matrixScale{
	{name: "dpi100", scale: 1.0},
	{name: "dpi150", scale: 1.5},
	{name: "dpi200", scale: 2.0},
}

var geometryMatrixLocales = []string{
	i18n.LangZhCN,
	i18n.LangEnUS,
}

var geometryMatrixPages60 = []layoutPageCase{
	{name: "overview", page: PageOverview60},
	{name: "island", page: PageIsland60, islandSection: islandSectionOverview},
	{name: "focus", page: PageFocus60},
	{name: "widgets", page: PageWidgets},
	{name: "settings", page: PageSettings, isSettings: true},
	{name: "quota", page: PageQuota60},
	{name: "mail", page: PageMail60},
	{name: "hydration", page: PageHydration60},
	{name: "sedentary", page: PageSedentary60},
}

var diagMatrixErrors int

func matrixErrorf(t *testing.T, format string, args ...any) {
	t.Helper()
	msg := fmt.Sprintf(format, args...)
	if diagMatrixErrors < 8 {
		diagMatrixErrors++
		fmt.Printf("::error::[layout_matrix] %s\n", msg)
	}
	t.Error(msg)
}

func assertInteractiveGeometryInvariants(t *testing.T, contextLabel string, nodes []ui.AccessInfo, vpW, vpH float32) int {
	t.Helper()
	const boundsTol float32 = 0.5
	const overlapTol float32 = 1.5

	var interactive []ui.AccessInfo
	for _, n := range nodes {
		if n.Offscreen {
			continue
		}
		r := n.Bounds
		if r.W <= 0 || r.H <= 0 {
			continue
		}
		if !isFiniteRect(r) {
			matrixErrorf(t, "%s: non-finite bounds for role=%v name=%q: %+v", contextLabel, n.Role, n.Name, r)
			continue
		}
		if !isInteractiveControlRole(n.Role) {
			continue
		}
		if r.X < -boundsTol || r.Y < -boundsTol || r.X+r.W > vpW+boundsTol || r.Y+r.H > vpH+boundsTol {
			matrixErrorf(t, "%s: interactive control out of viewport [0..%.0f, 0..%.0f]: role=%v name=%q rect=%+v",
				contextLabel, vpW, vpH, n.Role, n.Name, r)
		}
		interactive = append(interactive, n)
	}

	if len(interactive) == 0 {
		matrixErrorf(t, "%s: no visible interactive controls rendered", contextLabel)
		return 0
	}

	for i := 0; i < len(interactive); i++ {
		aNode := interactive[i]
		for j := i + 1; j < len(interactive); j++ {
			bNode := interactive[j]
			area := rectOverlapArea(aNode.Bounds, bNode.Bounds)
			if area <= overlapTol {
				continue
			}
			if rectApproxEqual(aNode.Bounds, bNode.Bounds, 1.5) {
				matrixErrorf(t, "%s: coincident interactive controls overlap (area=%.1f): [%v %q %+v] vs [%v %q %+v]",
					contextLabel, area, aNode.Role, aNode.Name, aNode.Bounds, bNode.Role, bNode.Name, bNode.Bounds)
				continue
			}
			if rectContains(aNode.Bounds, bNode.Bounds, 1.5) || rectContains(bNode.Bounds, aNode.Bounds, 1.5) {
				continue
			}
			matrixErrorf(t, "%s: sibling interactive controls overlap (area=%.1f): [%v %q %+v] vs [%v %q %+v]",
				contextLabel, area, aNode.Role, aNode.Name, aNode.Bounds, bNode.Role, bNode.Name, bNode.Bounds)
		}
	}
	return len(interactive)
}

// TestLayoutGeometryMatrixPages validates all 9 Pages60 routes across zh-CN and
// en-US, 100%/150%/200% DPI & TextScale, and standard/narrow viewports in
// default `go test ./...` runs with zero environment-variable skips.
func TestLayoutGeometryMatrixPages(t *testing.T) {
	t.Cleanup(func() {
		i18n.SetLanguage(i18n.LangZhCN)
	})

	if len(geometryMatrixPages60) != len(Pages60) {
		t.Fatalf("geometryMatrixPages60 count = %d, want %d (len(Pages60))", len(geometryMatrixPages60), len(Pages60))
	}

	const boundsTol float32 = 0.5

	for _, locale := range geometryMatrixLocales {
		t.Run(locale, func(t *testing.T) {
			i18n.SetLanguage(locale)
			for _, sc := range geometryMatrixScales {
				for _, vp := range geometryMatrixViewports {
					var currentApp *App
					var currentKey string
					hostView := func(c *ui.Context) {
						if currentApp == nil {
							return
						}
						ui.Box(c).Key(currentKey).Fill().Children(func() {
							currentApp.View(c)
						})
					}
					tt := ui.NewTesterWith(hostView, vp.w, vp.h, ui.TesterOptions{
						Preferences: ui.Preferences{
							TextScale:    sc.scale,
							ReduceMotion: true,
						},
					})
					tt.SetLocale(locale)
					tt.SetScale(sc.scale)

					for _, pg := range geometryMatrixPages60 {
						subName := fmt.Sprintf("%s/%s/%s", pg.name, sc.name, vp.name)
						t.Run(subName, func(t *testing.T) {
							a := newLayoutInvariantApp(t, pg)
							currentApp = a
							currentKey = fmt.Sprintf("page-%s-%s-%s-%s", locale, pg.name, sc.name, vp.name)
							// Two frames allow measured contentH/bodyHeight to settle into scroll containers.
							tt.Frame()
							tt.Frame()

							ctxLabel := fmt.Sprintf("page=%s locale=%s scale=%.1f viewport=%dx%d", pg.name, locale, sc.scale, vp.w, vp.h)

							if pg.isSettings {
								if a.settingsPanel.scroll.MaxX > boundsTol {
									matrixErrorf(t, "%s: settings panel horizontal overflow MaxX=%.2f", ctxLabel, a.settingsPanel.scroll.MaxX)
								}
								if a.settingsPanel.bodyHeight <= 0 {
									matrixErrorf(t, "%s: settings panel non-positive bodyHeight=%.2f", ctxLabel, a.settingsPanel.bodyHeight)
								}
							} else if pg.page == PageIsland60 {
								sec := pg.islandSection
								if a.islandSectionScroll60[sec].MaxX > boundsTol {
									matrixErrorf(t, "%s: island section %d horizontal overflow MaxX=%.2f", ctxLabel, sec, a.islandSectionScroll60[sec].MaxX)
								}
								if a.contentH[PageIsland60] <= 0 {
									matrixErrorf(t, "%s: non-positive contentH=%.2f", ctxLabel, a.contentH[PageIsland60])
								}
							} else {
								base := a.centerPage()
								if a.Scroll[base].MaxX > boundsTol {
									matrixErrorf(t, "%s: horizontal overflow MaxX=%.2f", ctxLabel, a.Scroll[base].MaxX)
								}
								if a.contentH[base] <= 0 {
									matrixErrorf(t, "%s: non-positive contentH=%.2f", ctxLabel, a.contentH[base])
								}
							}

							allNodes := tt.AccessAll()
							if len(allNodes) == 0 {
								t.Fatalf("%s: empty accessibility tree", ctxLabel)
							}

							vpW, vpH := float32(vp.w), float32(vp.h)
							assertInteractiveGeometryInvariants(t, ctxLabel, allNodes, vpW, vpH)

							// Verify caption close button is locatable via tt.Find and stays within window bounds.
							closeLabel := i18n.Tr("关闭")
							if rect, ok := tt.Find(closeLabel); ok {
								if !isFiniteRect(rect) || rect.X < -boundsTol || rect.Y < -boundsTol || rect.X+rect.W > vpW+boundsTol || rect.Y+rect.H > vpH+boundsTol {
									matrixErrorf(t, "%s: tt.Find(%q) out of bounds: %+v", ctxLabel, closeLabel, rect)
								}
							}
						})
					}
				}
			}
		})
	}
}

type modalMatrixCase struct {
	name      string
	setup     func(t *testing.T, a *App)
	findProbe func() string
}

// TestLayoutGeometryMatrixModals validates all 14 modal dialogs wired in
// dialogs_hook.go across zh-CN and en-US, 100%/150%/200% DPI & TextScale, and
// standard/narrow viewports in default `go test ./...` runs.
func TestLayoutGeometryMatrixModals(t *testing.T) {
	t.Cleanup(func() {
		i18n.SetLanguage(i18n.LangZhCN)
	})

	origFonts := systemFamiliesCache
	systemFamiliesCache = []string{"Segoe UI", "Microsoft YaHei UI", "Cascadia Mono", "Consolas"}
	t.Cleanup(func() {
		systemFamiliesCache = origFonts
	})

	modals := []modalMatrixCase{
		{
			name: "wechatWarningView",
			setup: func(_ *testing.T, a *App) {
				a.wechatWarning = &wechatWarning{id: "matrix-wechat", armed: false}
			},
			findProbe: func() string { return i18n.Tr("取消启用微信提醒") },
		},
		{
			name: "sponsorDialogView",
			setup: func(_ *testing.T, a *App) {
				a.sponsorOpen = true
			},
			findProbe: func() string { return i18n.Tr("关闭") },
		},
		{
			name: "updateNotesView",
			setup: func(_ *testing.T, a *App) {
				a.updateNotes = &updateNotes{
					version: "1.0.0",
					channel: "stable",
					source:  "GitHub",
					paragraphs: []string{
						"修复多 DPI 缩放下的控制中心与弹窗几何布局。",
						"Improve layout geometry reflow under 150% and 200% DPI.",
					},
				}
			},
			findProbe: func() string { return i18n.Tr("稍后更新") },
		},
		{
			name: "quotaSourcesDialog",
			setup: func(_ *testing.T, a *App) {
				a.quotaSources.open = true
			},
			findProbe: func() string { return "关闭额度来源" },
		},
		{
			name: "mailDialog",
			setup: func(_ *testing.T, a *App) {
				a.mailOpen = true
			},
			findProbe: func() string { return i18n.Tr("连接邮箱") },
		},
		{
			name: "cityPromptView",
			setup: func(_ *testing.T, a *App) {
				a.cityPrompt = &cityPromptState{text: "Shanghai"}
			},
			findProbe: func() string { return "保存城市" },
		},
		{
			name: "colorPickerView",
			setup: func(_ *testing.T, a *App) {
				a.openPicker("IslandDynamicSeedColor", "主题色", 0xA9E6CD, 0xA9E6CD)
			},
			findProbe: func() string { return "随机颜色" },
		},
		{
			name: "ruleDialog",
			setup: func(t *testing.T, a *App) {
				saved := dialogUI
				t.Cleanup(func() { dialogUI = saved })
				a.openRuleDialog("")
			},
			findProbe: func() string { return "保存应用提醒" },
		},
		{
			name: "quickReminderDialog",
			setup: func(t *testing.T, a *App) {
				saved := dialogUI
				t.Cleanup(func() { dialogUI = saved })
				a.openQuickReminder()
			},
			findProbe: func() string { return i18n.Tr("解析时间") },
		},
		{
			name: "widgetEditorView",
			setup: func(_ *testing.T, a *App) {
				a.widgetEditor = &widgetEditorState{
					id:      "matrix-widget-1",
					kind:    "clock",
					title:   "Clock",
					opacity: "95",
					scale:   "100",
					config:  map[string]any{},
				}
			},
			findProbe: func() string { return i18n.Tr("保存桌面组件") },
		},
		{
			name: "overviewEditorView",
			setup: func(_ *testing.T, a *App) {
				a.overviewEditor = &overviewEditorState{
					kind:   "weather",
					title:  "Weather",
					field:  "city",
					label:  "城市",
					value:  "上海",
					limit:  64,
					config: map[string]any{},
				}
			},
			findProbe: func() string { return i18n.Tr("保存组件设置") },
		},
		{
			name: "todoDialogView",
			setup: func(t *testing.T, a *App) {
				saved := todoDialogDraft
				t.Cleanup(func() { todoDialogDraft = saved })
				a.openTodoDialog("")
			},
			findProbe: func() string { return i18n.Tr("保存待办") },
		},
		{
			name: "fontPickerView",
			setup: func(_ *testing.T, a *App) {
				a.openFontPicker()
			},
			findProbe: func() string { return i18n.Tr("恢复默认") },
		},
		{
			name: "gestureTutorialView",
			setup: func(_ *testing.T, a *App) {
				a.gestureTutorial = &gestureTutorial{
					id:    "matrix-gesture",
					step:  "",
					index: 0,
					total: 4,
				}
			},
			findProbe: func() string { return i18n.Tr("跳过教程") },
		},
	}

	const boundsTol float32 = 0.5

	for _, locale := range geometryMatrixLocales {
		t.Run(locale, func(t *testing.T) {
			i18n.SetLanguage(locale)
			for _, sc := range geometryMatrixScales {
				for _, vp := range geometryMatrixViewports {
					var currentApp *App
					var currentKey string
					modalHostView := func(c *ui.Context) {
						if currentApp == nil {
							return
						}
						w, h := c.Size()
						currentApp.Palette = BuildPalette(&currentApp.Prefs, currentApp.settings(), currentApp.State, c.Preferences().HighContrast)
						currentApp.frameNow = c.Now()
						ui.Box(c).Key(currentKey).Fill().Children(func() {
							currentApp.dialogViews(c, w, h)
						})
					}
					tt := ui.NewTesterWith(modalHostView, vp.w, vp.h, ui.TesterOptions{
						Preferences: ui.Preferences{
							TextScale:    sc.scale,
							ReduceMotion: true,
						},
					})
					tt.SetLocale(locale)
					tt.SetScale(sc.scale)

					for _, mc := range modals {
						subName := fmt.Sprintf("%s/%s/%s", mc.name, sc.name, vp.name)
						t.Run(subName, func(t *testing.T) {
							a := newLayoutInvariantApp(t, layoutPageCase{name: "overview", page: PageOverview60})
							a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
							mc.setup(t, a)
							currentApp = a
							currentKey = fmt.Sprintf("modal-%s-%s-%s-%s", locale, mc.name, sc.name, vp.name)
							tt.Frame()
							tt.Frame()

							ctxLabel := fmt.Sprintf("modal=%s locale=%s scale=%.1f viewport=%dx%d", mc.name, locale, sc.scale, vp.w, vp.h)

							allNodes := tt.AccessAll()
							if len(allNodes) == 0 {
								t.Fatalf("%s: empty accessibility tree", ctxLabel)
							}

							vpW, vpH := float32(vp.w), float32(vp.h)
							assertInteractiveGeometryInvariants(t, ctxLabel, allNodes, vpW, vpH)

							if mc.findProbe != nil {
								probe := mc.findProbe()
								rect, ok := tt.Find(probe)
								if !ok {
									matrixErrorf(t, "%s: expected control %q not found via tt.Find", ctxLabel, probe)
								} else if !isFiniteRect(rect) || rect.W <= 0 || rect.H <= 0 ||
									rect.X < -boundsTol || rect.Y < -boundsTol ||
									rect.X+rect.W > vpW+boundsTol || rect.Y+rect.H > vpH+boundsTol {
									matrixErrorf(t, "%s: tt.Find(%q) invalid/out-of-bounds rect=%+v", ctxLabel, probe, rect)
								}
							}
						})
					}
				}
			}
		})
	}
}
