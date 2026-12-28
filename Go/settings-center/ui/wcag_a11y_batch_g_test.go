package ui

import (
	"math"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

func batchGContrastRatioRGB(fg, bg uint32) float64 {
	lum := func(c uint32) float64 {
		lin := func(v uint8) float64 {
			x := float64(v) / 255.0
			if x <= 0.03928 {
				return x / 12.92
			}
			return math.Pow((x+0.055)/1.055, 2.4)
		}
		r := lin(uint8((c >> 16) & 0xFF))
		g := lin(uint8((c >> 8) & 0xFF))
		b := lin(uint8(c & 0xFF))
		return 0.2126*r + 0.7152*g + 0.0722*b
	}
	l1, l2 := lum(fg), lum(bg)
	if l1 < l2 {
		l1, l2 = l2, l1
	}
	return (l1 + 0.05) / (l2 + 0.05)
}

func blendStyleColor(c style.Color, bg uint32) uint32 {
	a := float64(c.A) / 255.0
	br := float64((bg >> 16) & 0xFF)
	bgc := float64((bg >> 8) & 0xFF)
	bb := float64(bg & 0xFF)
	r := uint32(math.Round(float64(c.R)*a + br*(1-a)))
	g := uint32(math.Round(float64(c.G)*a + bgc*(1-a)))
	b := uint32(math.Round(float64(c.B)*a + bb*(1-a)))
	return (r << 16) | (g << 8) | b
}

// TestBatchGNoFocusRingFalseOrUnlabeledImages guards against regressions of
// explicit .FocusRing(false) suppression and unlabeled ui.Image calls.
func TestBatchGNoFocusRingFalseOrUnlabeledImages(t *testing.T) {
	entries, err := os.ReadDir(".")
	if err != nil {
		t.Fatalf("readdir: %v", err)
	}
	for _, entry := range entries {
		name := entry.Name()
		if entry.IsDir() || !strings.HasSuffix(name, ".go") || strings.HasSuffix(name, "_test.go") {
			continue
		}
		raw, err := os.ReadFile(filepath.Clean(name))
		if err != nil {
			t.Fatalf("read %s: %v", name, err)
		}
		src := string(raw)
		if strings.Contains(src, "FocusRing(false)") {
			t.Errorf("%s contains forbidden FocusRing(false)", name)
		}
		lines := strings.Split(src, "\n")
		for i, line := range lines {
			if !strings.Contains(line, "ui.Image(") {
				continue
			}
			window := line
			if i+1 < len(lines) {
				window += "\n" + lines[i+1]
			}
			if i+2 < len(lines) {
				window += "\n" + lines[i+2]
			}
			if !strings.Contains(window, ".Label(") {
				t.Errorf("%s:%d ui.Image missing accessible .Label(...)", name, i+1)
			}
		}
	}
}

// TestBatchGSemanticRolesHitTargetsAndLiveRegions verifies Switch/Tab/CheckBox/LiveRegion
// UIA semantics and >=24x24 DIP hit targets.
func TestBatchGSemanticRolesHitTargetsAndLiveRegions(t *testing.T) {
	RegisterFonts()
	a := applyTestApp60(t)
	tok := theme60(&a.Palette)

	switched := false
	checked := false
	selectedTab := 0

	tt := ui.NewTester(func() {
		toggle60(&tok, 10, 10, switched, func() { switched = !switched }).Label("测试开关")
		tabItem60(&tok, "tab-a", "标签一", "标签一", 10, 60, 80, 32, selectedTab == 0, func() { selectedTab = 0 })
		segmented60(&tok, []string{"选项甲", "选项乙"}, 10, 110, 160, 30, selectedTab, func(i int) { selectedTab = i })
		a.todoCheck60(&tok, goTodo{ID: "todo-1", Title: "示例待办"}, 10, 160, checked, false)
		StatusBanner60(&tok, themes.ToneCritical, "", "保存失败", "请检查输入格式", 10, 200, 360, "", nil)
		StatusBanner60(&tok, themes.ToneSuccess, "", "已保存", "配置已生效", 10, 280, 360, "", nil)
	}, 420, 380)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()

	sw, ok := tt.AccessByRole(ui.RoleSwitch, "测试开关")
	if !ok {
		t.Fatal("toggle60 must expose ui.RoleSwitch")
	}
	if sw.Bounds.W < 24 || sw.Bounds.H < 24 {
		t.Errorf("toggle60 hit target too small: %+v, want >= 24x24", sw.Bounds)
	}

	tab, ok := tt.AccessByRole(ui.RoleTab, "标签一")
	if !ok {
		t.Fatal("tabItem60 must expose ui.RoleTab")
	}
	if tab.Bounds.W < 24 || tab.Bounds.H < 24 {
		t.Errorf("tabItem60 hit target too small: %+v, want >= 24x24", tab.Bounds)
	}
	if _, ok := tt.AccessByRole(ui.RoleTab, "选项甲"); !ok {
		t.Fatal("segmented60 item must expose ui.RoleTab")
	}

	cb, ok := tt.AccessByRole(ui.RoleCheckBox, "完成：示例待办")
	if !ok {
		t.Fatal("todoCheck60 must expose ui.RoleCheckBox")
	}
	if cb.Bounds.W < 24 || cb.Bounds.H < 24 {
		t.Errorf("todoCheck60 hit target too small: %+v, want >= 24x24", cb.Bounds)
	}

	if _, ok := tt.AccessByRole(ui.RoleAlert, "保存失败：请检查输入格式"); !ok {
		t.Fatal("critical StatusBanner60 must expose ui.RoleAlert")
	}
	if _, ok := tt.AccessByRole(ui.RoleStatus, "已保存：配置已生效"); !ok {
		t.Fatal("success StatusBanner60 must expose ui.RoleStatus")
	}
}

// TestBatchGLandmarksAndHeadings verifies native landmark roles and semantic headings on Shell60.
func TestBatchGLandmarksAndHeadings(t *testing.T) {
	_, tt := navigationTester60(t)
	tt.Frame()

	for _, tc := range []struct {
		role ui.AccessRole
		name string
	}{
		{ui.RoleNavigation, "主导航"},
		{ui.RoleBanner, "顶部工具栏"},
		{ui.RoleSearch, "全局搜索"},
		{ui.RoleMain, "主内容区"},
	} {
		if _, ok := tt.AccessByRole(tc.role, tc.name); !ok {
			t.Errorf("missing landmark role=%v name=%q", tc.role, tc.name)
		}
	}

	if _, ok := tt.AccessByRole(ui.RoleHeading, "概览"); !ok {
		t.Error("missing page title RoleHeading for 概览")
	}
}

// TestBatchGContrastTokensNeoSwissAndQuota verifies WCAG 2.2 AA and HighContrast contrast ratios
// for NeoSwiss tokens and Quota provider accents.
func TestBatchGContrastTokensNeoSwissAndQuota(t *testing.T) {
	modes := []struct {
		name         string
		dark         bool
		highContrast bool
		minText      float64
		minBorder    float64
	}{
		{"Light", false, false, 4.5, 3.0},
		{"Dark", true, false, 4.5, 3.0},
		{"HighContrastDark", true, true, 7.0, 4.5},
		{"HighContrastLight", false, true, 7.0, 4.5},
	}

	for _, m := range modes {
		t.Run(m.name, func(t *testing.T) {
			themeMode := "Light"
			if m.dark {
				themeMode = "Dark"
			}
			a := newTestApp(t)
			p := BuildPalette(&a.Prefs, map[string]any{"SettingsTheme": themeMode}, map[string]any{"systemHighContrast": m.highContrast})

			tk := buildNeoSwissTokens(&p)
			if r := batchGContrastRatioRGB(tk.textPrimary, tk.card); r < m.minText {
				t.Errorf("textPrimary/card contrast %.2f < %.1f", r, m.minText)
			}
			secOnCard := blendStyleColor(tk.textSecondary, tk.card)
			if r := batchGContrastRatioRGB(secOnCard, tk.card); r < m.minText {
				t.Errorf("textSecondary/card contrast %.2f < %.1f", r, m.minText)
			}
			unitOnCtrl := blendStyleColor(tk.textUnit, tk.control)
			if r := batchGContrastRatioRGB(unitOnCtrl, tk.control); r < m.minText {
				t.Errorf("textUnit/control contrast %.2f < %.1f", r, m.minText)
			}
			borderOnCard := blendStyleColor(tk.hairlineStrong, tk.card)
			if r := batchGContrastRatioRGB(borderOnCard, tk.card); r < m.minBorder {
				t.Errorf("hairlineStrong/card contrast %.2f < %.1f", r, m.minBorder)
			}
			if r := batchGContrastRatioRGB(tk.onAccent, tk.accent); r < m.minText {
				t.Errorf("onAccent/accent contrast %.2f < %.1f", r, m.minText)
			}
			if r := batchGContrastRatioRGB(tk.accent, tk.card); r < m.minText {
				t.Errorf("accent/card contrast %.2f < %.1f", r, m.minText)
			}
			if r := batchGContrastRatioRGB(tk.statusSuccess, tk.card); r < m.minText {
				t.Errorf("statusSuccess/card contrast %.2f < %.1f", r, m.minText)
			}
			if r := batchGContrastRatioRGB(tk.statusDanger, tk.card); r < m.minText {
				t.Errorf("statusDanger/card contrast %.2f < %.1f", r, m.minText)
			}

			tok := theme60(&p)
			for _, prov := range []string{"antigravity", "codex", "cursor", "claude"} {
				c := quotaProviderAccent60(&tok, prov)
				if r := batchGContrastRatioRGB(c, tok.surface); r < m.minBorder {
					t.Errorf("quota provider %s accent contrast %.2f < %.1f", prov, r, m.minBorder)
				}
			}
		})
	}
}

// TestBatchGFontPickerModalAndKeyboard verifies fontPickerView exposes RoleDialog, RoleListBox,
// RoleOption, labeled search input, and closes on Escape.
func TestBatchGFontPickerModalAndKeyboard(t *testing.T) {
	RegisterFonts()
	a := applyTestApp60(t)
	a.openFontPicker()

	tt := ui.NewTester(func() {
		st := a.signals()
		ui.Dynamic(func() {
			_ = st.rev.Get()
			st.building = true
			defer func() { st.building = false }()
			if a.fontPicker != nil {
				a.fontPickerView(1024, 720)
			}
		})
	}, 1024, 720)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()

	if _, ok := tt.AccessByRole(ui.RoleDialog, "选择字体 · 灵动岛"); !ok {
		t.Fatal("fontPickerView must expose ui.RoleDialog")
	}
	if _, ok := tt.AccessByRole(ui.RoleListBox, "可选字体列表"); !ok {
		t.Fatal("fontPickerView must expose ui.RoleListBox")
	}
	if _, ok := tt.AccessByRole(ui.RoleOption, "字体 Space Mono"); !ok {
		t.Fatal("fontPickerView must expose ui.RoleOption for builtin fonts")
	}
	if _, ok := tt.AccessByRole(ui.RoleTextField, "搜索字体名称"); !ok {
		t.Fatal("fontPickerView search input must expose accessible label")
	}

	// Escape must dismiss the modal font picker.
	dlg, _ := tt.AccessByRole(ui.RoleDialog, "选择字体 · 灵动岛")
	tt.ClickAt(ui.Point{X: dlg.Bounds.X + 40, Y: dlg.Bounds.Y + 30})
	tt.Frame()
	tt.Key(0, ui.KeyEscape)
	tt.Frame()
	if a.fontPicker != nil {
		t.Fatal("pressing Escape did not close fontPickerView modal")
	}
}

// TestBatchGTextScaleAndToastHoverPause verifies scaledLineHeight60 / LineHeight scaling,
// reducedMotion OS preference propagation, and Toast hover pause.
func TestBatchGTextScaleAndToastHoverPause(t *testing.T) {
	RegisterFonts()
	a := applyTestApp60(t)

	var baseLH, scaledLH float32
	rev1 := ui.NewSignal(0)
	tt := ui.NewTester(func() {
		ui.Dynamic(func() {
			_ = rev1.Get()
			baseLH = scaledLineHeight60(14)
		})
	}, 400, 300)
	tt.SetPreferences(ui.Preferences{TextScale: 1.0, ReduceMotion: true})
	rev1.Set(1)
	tt.Frame()

	rev2 := ui.NewSignal(0)
	tt2 := ui.NewTester(func() {
		ui.Dynamic(func() {
			_ = rev2.Get()
			scaledLH = scaledLineHeight60(14)
		})
	}, 400, 300)
	tt2.SetPreferences(ui.Preferences{TextScale: 1.5, ReduceMotion: true})
	rev2.Set(1)
	tt2.Frame()

	if scaledLH <= baseLH*1.4 {
		t.Errorf("scaledLineHeight60(14) did not scale with TextScale=1.5: base=%.2f scaled=%.2f", baseLH, scaledLH)
	}

	// Toast pauses auto-dismiss while hovered.
	a.toast = "配置已保存"
	a.toastAt = time.Now()
	a.toastHovered = true

	toastRev := ui.NewSignal(0)
	ttToast := ui.NewTester(func() {
		ui.Dynamic(func() {
			_ = toastRev.Get()
			a.toastView(&a.Palette)
		})
	}, 800, 600)
	ttToast.SetPreferences(ui.Preferences{ReduceMotion: true})
	toastRev.Set(1)
	ttToast.Frame()

	if _, ok := ttToast.AccessByRole(ui.RoleStatus, "配置已保存"); !ok {
		t.Fatal("toastView must expose ui.RoleStatus")
	}
	// Even after 6 seconds have elapsed, hovered toast remains visible.
	a.toastAt = time.Now().Add(-6 * time.Second)
	toastRev.Set(2)
	ttToast.Frame()
	if a.toast == "" {
		t.Fatal("hovered toast must not auto-dismiss")
	}
	// Once hover ends and deadline has passed, toast clears cleanly.
	a.toastHovered = false
	a.toastAt = time.Now().Add(-6 * time.Second)
	toastRev.Set(3)
	ttToast.Frame()
	if a.toast != "" {
		t.Fatal("unhovered expired toast should dismiss")
	}

	// reducedMotion respects OS ReduceMotion preference.
	a.Palette.ReducedMotion = true
	if !a.reducedMotion() {
		t.Fatal("App.reducedMotion() must return true when OS ReduceMotion is active")
	}
}
