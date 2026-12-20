package ui

import (
	"fmt"
	"math"
	"testing"
	"time"

	"dotisle/settings/i18n"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

type layoutViewport struct {
	name string
	w, h int
}

var layoutInvariantViewports = []layoutViewport{
	{name: "narrow-800x600", w: 800, h: 600},
	{name: "narrow-900x640", w: 900, h: 640},
	{name: "standard-1180x760", w: WindowW60, h: WindowH60},
	{name: "wide-1440x900", w: 1440, h: 900},
}

type layoutPageCase struct {
	name          string
	page          int
	islandSection int
	isSettings    bool
}

var layoutInvariantPages = []layoutPageCase{
	{name: "overview", page: PageOverview60},
	{name: "island-overview", page: PageIsland60, islandSection: 0},
	{name: "island-appearance", page: PageIsland60, islandSection: 1},
	{name: "island-behavior", page: PageIsland60, islandSection: 2},
	{name: "island-modules", page: PageIsland60, islandSection: 3},
	{name: "focus-todos", page: PageFocus60},
	{name: "widgets", page: PageWidgets},
	{name: "settings", page: PageSettings, isSettings: true},
	{name: "quota", page: PageQuota60},
	{name: "mail", page: PageMail60},
	{name: "hydration", page: PageHydration60},
	{name: "sedentary", page: PageSedentary60},
	{name: "notifications", page: PageNotifications},
	{name: "plugins", page: PagePlugins},
}

func isFiniteRect(r ui.Rect) bool {
	return !math.IsNaN(float64(r.X)) && !math.IsInf(float64(r.X), 0) &&
		!math.IsNaN(float64(r.Y)) && !math.IsInf(float64(r.Y), 0) &&
		!math.IsNaN(float64(r.W)) && !math.IsInf(float64(r.W), 0) &&
		!math.IsNaN(float64(r.H)) && !math.IsInf(float64(r.H), 0)
}

func rectOverlapArea(a, b ui.Rect) float32 {
	x0 := max(a.X, b.X)
	y0 := max(a.Y, b.Y)
	x1 := min(a.X+a.W, b.X+b.W)
	y1 := min(a.Y+a.H, b.Y+b.H)
	if x1 <= x0 || y1 <= y0 {
		return 0
	}
	return (x1 - x0) * (y1 - y0)
}

func rectContains(outer, inner ui.Rect, tol float32) bool {
	return inner.X >= outer.X-tol &&
		inner.Y >= outer.Y-tol &&
		inner.X+inner.W <= outer.X+outer.W+tol &&
		inner.Y+inner.H <= outer.Y+outer.H+tol
}

func rectApproxEqual(a, b ui.Rect, tol float32) bool {
	return math.Abs(float64(a.X-b.X)) <= float64(tol) &&
		math.Abs(float64(a.Y-b.Y)) <= float64(tol) &&
		math.Abs(float64(a.W-b.W)) <= float64(tol) &&
		math.Abs(float64(a.H-b.H)) <= float64(tol)
}

func isInteractiveControlRole(r ui.Role) bool {
	switch r {
	case ui.RoleButton,
		ui.RoleToggleButton,
		ui.RolePopUpButton,
		ui.RoleMenuButton,
		ui.RoleSwitch,
		ui.RoleCheckBox,
		ui.RoleRadio,
		ui.RoleSlider,
		ui.RoleTextField,
		ui.RoleComboBox,
		ui.RoleTab,
		ui.RoleMenuItem,
		ui.RoleLink:
		return true
	default:
		return false
	}
}

func isTextDisplayRole(r ui.Role) bool {
	return r == ui.RoleText || r == ui.RoleHeading
}

func newLayoutInvariantApp(t *testing.T, tc layoutPageCase) *App {
	t.Helper()
	today := time.Now().Format("2006-01-02")
	a := newTestApp(t)
	a.State["pendingPage"] = ""
	a.State["today"] = today
	a.State["now"] = "10:30"
	a.State["todos"] = []any{
		map[string]any{"id": "todo-1", "title": "提交季度产品评审报告", "date": today, "completed": false},
		map[string]any{"id": "todo-2", "title": "Review release checklist & QA metrics", "date": today, "completed": true},
	}
	a.State["notificationHistory"] = []any{
		map[string]any{
			"kind": "notice", "id": "n-1", "appId": "Windows.Mail",
			"appName": "Mail", "title": "Verification Code 482910",
			"body": "Your sign-in code expires in 5 minutes.", "date": today, "clock": "10:28",
		},
	}
	a.State["hydrationToday"] = map[string]any{"drankMl": float64(750), "goalMl": float64(2000)}
	a.State["plugins"] = map[string]any{
		"values": map[string]any{
			"hydration": map[string]any{"enabled": true, "intervalMinutes": float64(45), "goalMl": float64(2000), "servingMl": float64(250)},
			"sedentary": map[string]any{"enabled": true, "minutes": float64(50)},
		},
	}
	a.State["aiQuota"] = map[string]any{
		"settings": map[string]any{"enabled": true},
		"catalog": []any{
			map[string]any{"id": "codex", "name": "Codex", "category": "local"},
			map[string]any{"id": "claude", "name": "Claude", "category": "api"},
		},
		"readings": []any{
			map[string]any{"id": "codex", "name": "Codex", "percent": float64(68), "status": "ok"},
		},
	}
	a.layoutLoaded = true
	a.layout.QuickStartDismissed = true
	if tc.isSettings {
		a.openSettings(TabRoot)
	} else {
		a.Page = tc.page
		if tc.page == PageIsland60 {
			a.islandSection60 = tc.islandSection
		}
	}
	return a
}

// TestControlCenterLayoutGeometryInvariants enforces hard geometric invariants
// across all 9 DotIsle 1.0 pages (+ legacy notifications/plugins), both zh-CN
// and en-US locales, and narrow/standard/wide viewports:
//  1. Finite non-zero dimensions and minimum hit target floor on unclipped controls.
//  2. Zero out-of-bounds overflow and zero horizontal scroll overflow.
//  3. Zero illegal overlap among sibling interactive controls and text blocks.
//  4. Minimum readable text height (preventing vertical clipping).
func TestControlCenterLayoutGeometryInvariants(t *testing.T) {
	t.Cleanup(func() {
		i18n.SetLanguage(i18n.LangZhCN)
	})

	locales := []string{i18n.LangZhCN, i18n.LangEnUS}
	const boundsTol float32 = 0.5
	const overlapTol float32 = 1.5
	minTextH := themes.MinFontSize60 - 0.5 // clampSize60 guarantees >= 12 DIP font size

	for _, locale := range locales {
		t.Run(locale, func(t *testing.T) {
			i18n.SetLanguage(locale)
			for _, tc := range layoutInvariantPages {
				for _, vp := range layoutInvariantViewports {
					subName := fmt.Sprintf("%s/%s", tc.name, vp.name)
					t.Run(subName, func(t *testing.T) {
						a := newLayoutInvariantApp(t, tc)
						tt := ui.NewTester(a.View, vp.w, vp.h)
						tt.SetLocale(locale)
						// Two frames let measured contentH settle into scroll containers.
						tt.Frame()
						tt.Frame()

						// Invariant 2a: Zero horizontal scroll overflow & positive measured height.
						if tc.isSettings {
							if a.settingsPanel.scroll.MaxX > boundsTol {
								t.Errorf("settings panel horizontal overflow: MaxX=%.2f", a.settingsPanel.scroll.MaxX)
							}
							if a.settingsPanel.bodyHeight <= 0 {
								t.Errorf("settings panel non-positive bodyHeight=%.2f", a.settingsPanel.bodyHeight)
							}
						} else if tc.page == PageIsland60 {
							sec := tc.islandSection
							if a.islandSectionScroll60[sec].MaxX > boundsTol {
								t.Errorf("island section %d horizontal overflow: MaxX=%.2f", sec, a.islandSectionScroll60[sec].MaxX)
							}
							if a.contentH[PageIsland60] <= 0 {
								t.Errorf("island page non-positive contentH=%.2f", a.contentH[PageIsland60])
							}
						} else {
							base := a.centerPage()
							if a.Scroll[base].MaxX > boundsTol {
								t.Errorf("page %s horizontal overflow: MaxX=%.2f", tc.name, a.Scroll[base].MaxX)
							}
							if a.contentH[base] <= 0 {
								t.Errorf("page %s non-positive contentH=%.2f", tc.name, a.contentH[base])
							}
						}

						allNodes := tt.AccessAll()
						if len(allNodes) == 0 {
							t.Fatalf("empty accessibility/layout tree for %s (%s, %dx%d)", tc.name, locale, vp.w, vp.h)
						}

						var interactive []ui.AccessInfo
						var texts []ui.AccessInfo
						vpW, vpH := float32(vp.w), float32(vp.h)

						for _, n := range allNodes {
							if n.Offscreen {
								continue
							}
							r := n.Bounds
							if r.W <= 0 || r.H <= 0 {
								continue
							}

							// Invariant 1a: Finite positive dimensions.
							if !isFiniteRect(r) {
								t.Errorf("non-finite bounds for role=%v name=%q: %+v", n.Role, n.Name, r)
								continue
							}

							// Invariant 2b: Completely inside window bounds (zero overflow).
							if r.X < -boundsTol || r.Y < -boundsTol || r.X+r.W > vpW+boundsTol || r.Y+r.H > vpH+boundsTol {
								t.Errorf("element out of window bounds [0..%.0f, 0..%.0f]: role=%v name=%q rect=%+v",
									vpW, vpH, n.Role, n.Name, r)
							}

							// Touching top/bottom scroll clip edge may legitimately clip height.
							clippedVertically := r.Y <= contentTop60+2 && r.Y >= contentTop60-4 ||
								r.Y+r.H >= vpH-24

							if isInteractiveControlRole(n.Role) {
								interactive = append(interactive, n)
								// Invariant 1b: Minimum clickable hit target for unclipped controls.
								if !clippedVertically {
									if r.W < MinHitTargetDIP-boundsTol || r.H < MinHitTargetDIP-boundsTol {
										t.Errorf("interactive control below %.0f DIP hit target: role=%v name=%q size=%.1fx%.1f at (%.1f,%.1f)",
											MinHitTargetDIP, n.Role, n.Name, r.W, r.H, r.X, r.Y)
									}
								}
							} else if isTextDisplayRole(n.Role) {
								texts = append(texts, n)
								// Invariant 4: Minimum readable text height (no vertical squashing/clipping).
								if !clippedVertically && r.H < minTextH {
									t.Errorf("text node height %.2f below minimum %.2f DIP: role=%v name=%q rect=%+v",
										r.H, minTextH, n.Role, n.Name, r)
								}
							}
						}

						if len(interactive) == 0 {
							t.Errorf("no visible interactive controls rendered on %s (%s, %dx%d)", tc.name, locale, vp.w, vp.h)
						}

						// Invariant 3a: Zero illegal overlap among sibling interactive controls.
						for i := 0; i < len(interactive); i++ {
							aNode := interactive[i]
							for j := i + 1; j < len(interactive); j++ {
								bNode := interactive[j]
								area := rectOverlapArea(aNode.Bounds, bNode.Bounds)
								if area <= overlapTol {
									continue
								}
								// Coincident controls are always an overlap defect.
								if rectApproxEqual(aNode.Bounds, bNode.Bounds, 1.5) {
									t.Errorf("coincident interactive controls overlap (area=%.1f): [%v %q %+v] vs [%v %q %+v]",
										area, aNode.Role, aNode.Name, aNode.Bounds, bNode.Role, bNode.Name, bNode.Bounds)
									continue
								}
								// Nested child control strictly inside a parent container control is valid.
								if rectContains(aNode.Bounds, bNode.Bounds, 1.5) || rectContains(bNode.Bounds, aNode.Bounds, 1.5) {
									continue
								}
								t.Errorf("sibling interactive controls overlap (area=%.1f): [%v %q %+v] vs [%v %q %+v]",
									area, aNode.Role, aNode.Name, aNode.Bounds, bNode.Role, bNode.Name, bNode.Bounds)
							}
						}

						// Invariant 3b: Zero illegal overlap among sibling visible text blocks.
						for i := 0; i < len(texts); i++ {
							aNode := texts[i]
							for j := i + 1; j < len(texts); j++ {
								bNode := texts[j]
								area := rectOverlapArea(aNode.Bounds, bNode.Bounds)
								if area <= overlapTol {
									continue
								}
								if rectContains(aNode.Bounds, bNode.Bounds, 1.5) || rectContains(bNode.Bounds, aNode.Bounds, 1.5) {
									continue
								}
								t.Errorf("sibling text blocks overlap (area=%.1f): [%q %+v] vs [%q %+v]",
									area, aNode.Name, aNode.Bounds, bNode.Name, bNode.Bounds)
							}
						}
					})
				}
			}
		})
	}
}
