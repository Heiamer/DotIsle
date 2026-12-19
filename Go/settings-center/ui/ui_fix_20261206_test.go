package ui

import (
	"os"
	"path/filepath"
	"reflect"
	"slices"
	"testing"
	"time"

	"dotisle/settings/prefs"
	"github.com/egoist/mygo/ui"
)

func recordUIFixFrame(t *testing.T, name string, tester *ui.Tester) {
	t.Helper()
	if dir := os.Getenv("DOTISLE_UI_FIX_CAPTURE"); dir != "" {
		if err := os.MkdirAll(dir, 0755); err != nil {
			t.Fatal(err)
		}
		if err := saveCapture60(dir, name, tester.Image(), tester.Texts()); err != nil {
			t.Fatal(err)
		}
	}
}

func clickUIFix(t *testing.T, tester *ui.Tester, label string) {
	t.Helper()
	if err := tester.Click(label); err != nil {
		t.Fatalf("%s: %v", label, err)
	}
	tester.Advance(time.Second)
	tester.Frame()
}

func TestUIFixOverviewVisibility(t *testing.T) {
	a := newTestApp(t)
	a.Shell60, a.Page = true, PageOverview60
	tester := ui.NewTester(a.View, 1200, 820)
	tester.SetPreferences(ui.Preferences{ReduceMotion: true, TextScale: 1})
	tester.Frame()
	clickUIFix(t, tester, "编辑布局")
	recordUIFixFrame(t, "01-overview-layout", tester)
	clickUIFix(t, tester, "显示音乐与歌词")
	clickUIFix(t, tester, "取消")
	if a.layoutEdit60 || !a.cardVisible60("music") {
		t.Fatal("cancel did not restore the saved selection")
	}
	clickUIFix(t, tester, "编辑布局")
	for _, id := range defaultCards60 {
		clickUIFix(t, tester, "显示"+overviewLabel60(id))
	}
	clickUIFix(t, tester, "保存")
	if a.layoutEdit60 || !tester.HasText("没有显示的概览卡片") {
		t.Fatal("explicit empty layout was not rendered")
	}
	saved, err := prefs.LoadCenterLayout(filepath.Join(a.Data, "center-layout.json"))
	if err != nil || saved.OverviewCards == nil || len(saved.OverviewCards) != 0 {
		t.Fatalf("empty selection did not persist: %v %v", saved, err)
	}
	clickUIFix(t, tester, "编辑布局")
	clickUIFix(t, tester, "恢复默认")
	clickUIFix(t, tester, "保存")
	if !slices.Equal(a.visibleCards60(), defaultCards60) {
		t.Fatal("restore defaults did not apply")
	}
}

func TestUIFixIslandModuleDrag(t *testing.T) {
	a := newTestApp(t)
	a.Shell60, a.Page = true, PageIsland60
	var committedOrder []string
	a.onCommand = func(name string, value any) {
		if name == "update" {
			if payload, ok := value.(map[string]any); ok && payload["key"] == "IslandModuleOrder" {
				committedOrder, _ = payload["value"].([]string)
			}
		}
	}
	tester := ui.NewTester(a.View, 1200, 860)
	tester.SetPreferences(ui.Preferences{ReduceMotion: true, TextScale: 1})
	tester.Frame()
	tester.Frame()
	recordUIFixFrame(t, "04-island-settings", tester)
	from, ok := tester.Find("拖动调整音乐与歌词顺序")
	if !ok {
		t.Fatal("missing drag grip")
	}
	x, y := from.X+from.W/2, from.Y+from.H/2
	tester.Press(x, y)
	for i := 1; i <= 10; i++ {
		tester.Move(x, y+float32(i)*12)
	}
	tester.Frame()
	recordUIFixFrame(t, "03-module-drag-target", tester)
	tester.Release(x, y+120)
	tester.Frame()
	order := a.readIslandNative60().order
	if order[2] != "music" || order[0] != "devices" {
		t.Fatal(order)
	}
	if !slices.Equal(committedOrder, order) {
		t.Fatalf("drag did not commit immediately: got %v, want %v", committedOrder, order)
	}
}

func TestUIFixWorkflowEditorAndSettingsRoute(t *testing.T) {
	a := newTestApp(t)
	a.Shell60, a.Page = true, PageFocus60
	oldMode, oldStages := focusUI.mode, workflowUI.stages
	defer func() { focusUI.mode, workflowUI.stages = oldMode, oldStages; fdClose() }()
	focusUI.mode = 3
	a.wfDraftReset()
	tester := ui.NewTester(a.View, 1200, 820)
	tester.SetPreferences(ui.Preferences{ReduceMotion: true, TextScale: 1})
	tester.Frame()
	clickUIFix(t, tester, "编辑")
	if focusDialog.kind != fdWorkflow60 {
		t.Fatal("workflow Edit did not open the stage editor")
	}
	recordUIFixFrame(t, "06-workflow-editor", tester)
	clickUIFix(t, tester, "模块库")
	recordUIFixFrame(t, "06-module-library", tester)
	a.openSettings(TabIslandFirst)
	tester.Frame()
	if focusDialog.kind != fdNone || tester.HasText("流程模块库") || tester.HasText("收起时样式 · 展开卡片共用") {
		t.Fatal("settings and the underlying editor overlap")
	}
	recordUIFixFrame(t, "11-island-settings", tester)
}

func TestUIFixPageMotion(t *testing.T) {
	a := newTestApp(t)
	a.Shell60, a.Page = true, PageOverview60
	tester := ui.NewTester(a.View, 1200, 820)
	tester.SetPreferences(ui.Preferences{TextScale: 1})
	tester.Frame()
	a.Page = PageIsland60
	tester.Frame()
	tester.Advance(45 * time.Millisecond)
	tester.Frame()
	early := tester.Image()
	recordUIFixFrame(t, "13-page-entering", tester)
	tester.Advance(motionStandard)
	tester.Frame()
	if reflect.DeepEqual(early, tester.Image()) {
		t.Fatal("the route did not animate from its entry pose")
	}
	recordUIFixFrame(t, "13-page-settled", tester)

	tester.SetPreferences(ui.Preferences{ReduceMotion: true, TextScale: 1})
	a.Page = PageOverview60
	tester.Frame()
	a.Page = PageIsland60
	tester.Frame()
	tester.Frame()
	reduced := tester.Image()
	tester.Advance(motionStandard)
	tester.Frame()
	if !reflect.DeepEqual(reduced, tester.Image()) {
		t.Fatal("the route continued to animate with reduced motion enabled")
	}
}
