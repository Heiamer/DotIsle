package ui

import (
	"os"
	"reflect"
	"slices"
	"testing"
	"time"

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
	// 验证概览首页恢复，且灵动岛页的 Issue #30 新手速查与 30 秒教程交互正常。
	a := newTestApp(t)
	a.Shell60, a.Page = true, PageOverview60
	tester := ui.NewTester(a.View, 1200, 1100)
	tester.SetPreferences(ui.Preferences{ReduceMotion: true, TextScale: 1})
	tester.Frame()
	if _, ok := tester.Find("概览"); !ok {
		t.Fatal("概览入口应显示在左侧导航轨首位")
	}
	clickUIFix(t, tester, "编辑布局")
	clickUIFix(t, tester, "取消")

	a.navigate(PageIsland60)
	tester.Frame()
	clickUIFix(t, tester, "展开指南")
	if !a.guideCollapsed60 {
		t.Fatal("展开新手引导卡未生效")
	}
	clickUIFix(t, tester, "收起指南")
	if a.guideCollapsed60 {
		t.Fatal("收起新手引导卡未生效")
	}
	clickUIFix(t, tester, "30 秒教程")
	if a.gestureTutorial == nil {
		t.Fatal("点击 30 秒教程未启动交互实操引导")
	}
}

func TestUIFixIslandModuleDrag(t *testing.T) {
	a := newTestApp(t)
	a.Shell60, a.Page = true, PageIsland60
	a.onRequest = func(_ string, _ any) (map[string]any, error) { return map[string]any{"success": true}, nil }
	tester := ui.NewTester(a.View, 1200, 2200)
	tester.SetPreferences(ui.Preferences{ReduceMotion: true, TextScale: 1})
	tester.Frame()
	tester.Frame()
	recordUIFixFrame(t, "04-island-settings", tester)
	from, ok := tester.Find("拖动调整音乐与歌词顺序")
	if !ok {
		t.Fatal("missing drag grip")
	}
	x, y := from.X+from.W/2, from.Y+from.H/2
	tester.Press(ui.Point{X: x, Y: y}, 0)
	for i := 1; i <= 10; i++ {
		tester.MoveTo(ui.Point{X: x, Y: y + float32(i)*11})
	}
	tester.Frame()
	recordUIFixFrame(t, "03-module-drag-target", tester)
	tester.Release(ui.Point{X: x, Y: y + 110})
	tester.Frame()
	if a.islandDraft.order[2] != "music" || a.islandDraft.order[0] != "devices" {
		t.Fatal(a.islandDraft.order)
	}
	fresh := newTestApp(t)
	fresh.Data = a.Data
	fresh.ensureIslandDraft60()
	if !slices.Equal(fresh.islandDraft.order, a.islandDraft.order) {
		t.Fatal("order did not restore")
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
	a.Refresh()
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
	a.Refresh()
	tester.Frame()
	a.Page = PageIsland60
	a.Refresh()
	tester.Frame()
	tester.Frame()
	reduced := tester.Image()
	tester.Advance(motionStandard)
	tester.Frame()
	if !reflect.DeepEqual(reduced, tester.Image()) {
		t.Fatal("the route continued to animate with reduced motion enabled")
	}
}
