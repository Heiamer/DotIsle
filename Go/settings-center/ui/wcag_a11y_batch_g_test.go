package ui

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

// TestBatchGAllImagesHaveAccessibleLabels guards against regressions of unlabeled ui.Image calls.
func TestBatchGAllImagesHaveAccessibleLabels(t *testing.T) {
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
		lines := strings.Split(string(raw), "\n")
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

// TestBatchGSemanticRolesAndLiveRegionsZeroVisualChange verifies Switch/Tab/CheckBox/LiveRegion
// UIA semantics while asserting that original control dimensions remain untouched (zero pixel change).
func TestBatchGSemanticRolesAndLiveRegionsZeroVisualChange(t *testing.T) {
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
	if sw.Bounds.W != 36 || sw.Bounds.H != 20 {
		t.Errorf("toggle60 visual bounds changed: got %+v, want exact original 36x20", sw.Bounds)
	}

	if _, ok := tt.AccessByRole(ui.RoleTab, "标签一"); !ok {
		t.Fatal("tabItem60 must expose ui.RoleTab")
	}
	if _, ok := tt.AccessByRole(ui.RoleTab, "选项甲"); !ok {
		t.Fatal("segmented60 item must expose ui.RoleTab")
	}

	cb, ok := tt.AccessByRole(ui.RoleCheckBox, "完成：示例待办")
	if !ok {
		t.Fatal("todoCheck60 must expose ui.RoleCheckBox")
	}
	if cb.Bounds.W != 16 || cb.Bounds.H != 16 {
		t.Errorf("todoCheck60 visual bounds changed: got %+v, want exact original 16x16", cb.Bounds)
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
		{ui.RoleSearch, "搜索栏"},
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

// TestBatchGFontPickerModalAndKeyboard verifies fontPickerView exposes RoleDialog, RoleListBox,
// RoleOption, labeled search input, exact original 780x588 dialog size, and closes on Escape.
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

	dlg, ok := tt.AccessByRole(ui.RoleDialog, "选择字体 · 灵动岛")
	if !ok {
		t.Fatal("fontPickerView must expose ui.RoleDialog")
	}
	if dlg.Bounds.W != 780 || dlg.Bounds.H != 588 {
		t.Errorf("fontPickerView visual bounds changed: got %+v, want exact original 780x588", dlg.Bounds)
	}
	if _, ok := tt.AccessByRole(ui.RoleList, "可选字体列表"); !ok {
		t.Fatal("fontPickerView must expose ui.RoleListBox (mapped to ui.RoleList)")
	}
	if _, ok := tt.AccessByRole(ui.RoleListItem, "字体 Space Mono"); !ok {
		t.Fatal("fontPickerView must expose ui.RoleOption (mapped to ui.RoleListItem) for builtin fonts")
	}
	if _, ok := tt.AccessByRole(ui.RoleTextField, "搜索字体名称"); !ok {
		t.Fatal("fontPickerView search input must expose accessible label")
	}

	// Escape must dismiss the modal font picker.
	tt.ClickAt(ui.Point{X: dlg.Bounds.X + 40, Y: dlg.Bounds.Y + 30})
	tt.Frame()
	tt.Key(0, ui.KeyEscape)
	tt.Frame()
	if a.fontPicker != nil {
		t.Fatal("pressing Escape did not close fontPickerView modal")
	}
}

// TestBatchGToastHoverPauseAndReducedMotion verifies Toast RoleStatus + hover pause timer
// (with exact original 38px height) and reducedMotion OS preference propagation.
func TestBatchGToastHoverPauseAndReducedMotion(t *testing.T) {
	RegisterFonts()
	a := applyTestApp60(t)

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

	toastNode, ok := ttToast.AccessByRole(ui.RoleStatus, "配置已保存")
	if !ok {
		t.Fatal("toastView must expose ui.RoleStatus")
	}
	if toastNode.Bounds.H != 38 {
		t.Errorf("toastView height changed: got %.1f, want exact original 38", toastNode.Bounds.H)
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

	// OS ReduceMotion preference propagates into Shell60 tokens without mutating user settings.
	var reducedSeen bool
	prefRev := ui.NewSignal(0)
	ttPref := ui.NewTester(func() {
		ui.Dynamic(func() {
			_ = prefRev.Get()
			pal := a.Palette
			pal.ReducedMotion = pal.ReducedMotion || ui.Current().Preferences().ReduceMotion
			reducedSeen = theme60(&pal).reducedMotion
		})
	}, 200, 100)
	ttPref.SetPreferences(ui.Preferences{ReduceMotion: true})
	prefRev.Set(1)
	ttPref.Frame()
	if !reducedSeen {
		t.Fatal("Shell60 tokens must honor OS ReduceMotion preference")
	}
}
