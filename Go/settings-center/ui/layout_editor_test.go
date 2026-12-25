package ui

import (
	"encoding/json"
	"testing"

	"github.com/egoist/mygo/ui"
)

// Geometry is a fixed IPC fixture here. Native geometry is covered by the DLL
// acceptance; these tests exercise editor input and draft/history ownership.
func editorFixture(t *testing.T) *App {
	t.Helper()
	saved := nativeMusicLayout
	t.Cleanup(func() { nativeMusicLayout = saved })
	nativeMusicLayout = func(value any) (map[string]any, error) {
		value = value.(map[string]any)["draft"]
		layout := musicLayout{Version: 1, Modules: []musicSlot{{"header", true}, {"controls", true}}, CoverSize: 60, ShowCover: true, Controls: []int{4}, TransportTheme: "Layered", BarStyle: "Normal", ThumbStyle: "Pill"}
		if value != nil {
			if err := json.Unmarshal([]byte(layoutJSON(value)), &layout); err != nil {
				return nil, err
			}
		}
		title := musicElement{ID: 1, Label: "歌曲标题", Resizable: true, X: 24, Y: 60, W: 300, H: 24}
		for _, placement := range layout.Elements {
			if placement.Element == title.ID {
				title.X, title.Y = placement.X, placement.Y
				if placement.Width != nil {
					title.W = *placement.Width
				}
			}
		}
		return map[string]any{"layout": layout, "elements": []musicElement{title}, "height": float64(200)}, nil
	}
	a := newTestApp(t)
	a.State["pendingPage"] = ""
	a.Page, a.SettingsTab = PageSettings, 135
	return a
}

func TestLayoutSlidersStayBesidePreviewAndCreateOneUndoPerGesture(t *testing.T) {
	a := editorFixture(t)
	tt := ui.NewTester(a.View, 1200, 800)
	tt.Frame()
	preview, ok := tt.Find("布局预览面板")
	if !ok {
		t.Fatal("preview missing")
	}
	r, ok := tt.Find("布局横向")
	if !ok || r.Y < preview.Y || r.Y+r.H > preview.Y+preview.H || r.X < preview.X+preview.W {
		t.Fatal("position slider escaped inspector", preview, r)
	}
	before := layoutJSON(a.musicEditor.Draft)
	tt.Press(ui.Point{X: r.X + r.W*.2, Y: r.Y + r.H/2}, 0)
	tt.Frame()
	tt.MoveTo(ui.Point{X: r.X + r.W*.6, Y: r.Y + r.H/2})
	tt.Frame()
	if layoutJSON(a.musicEditor.Draft) == before || len(a.musicEditor.Undo) != 0 {
		t.Fatal("slider did not stream its draft during drag")
	}
	tt.Release(ui.Point{X: r.X + r.W*.6, Y: r.Y + r.H/2})
	tt.Frame()
	if len(a.musicEditor.Undo) != 1 {
		t.Fatal("slider created more than one undo entry", len(a.musicEditor.Undo))
	}
	if err := tt.Click("布局撤销"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if layoutJSON(a.musicEditor.Draft) != before {
		t.Fatal("undo did not restore layout")
	}
	if a.musicEditor.Sliders["横向"].Value != 24 {
		t.Fatal("slider ignored undo snapshot")
	}
	r, _ = tt.Find("布局宽度")
	tt.ClickAt(ui.Point{X: r.X + r.W*.4, Y: r.Y + r.H/2})
	tt.Frame()
	if a.musicEditor.Geometry[0].W == 300 {
		t.Fatal("clicking width slider did not change geometry")
	}
}

func TestMusicLayoutClickDragUndoAndRedo(t *testing.T) {
	a := editorFixture(t)
	tt := ui.NewTester(a.View, 1200, 800)
	tt.Frame()
	before := layoutJSON(a.musicEditor.Draft)
	r, ok := tt.Find("布局元素歌曲标题")
	if !ok {
		t.Fatal("layout element missing", tt.Texts())
	}
	x, y := r.X+r.W/2, r.Y+r.H/2
	tt.ClickAt(ui.Point{X: x, Y: y})
	tt.Frame()
	if layoutJSON(a.musicEditor.Draft) != before || len(a.musicEditor.Undo) != 0 || a.musicEditor.Selected != 1 {
		t.Fatal("selection changed layout or created undo history")
	}
	tt.Press(ui.Point{X: x, Y: y}, 0)
	tt.Frame()
	tt.MoveTo(ui.Point{X: x + 36, Y: y + 18})
	tt.Frame()
	tt.Release(ui.Point{X: x + 36, Y: y + 18})
	tt.Frame()
	after := layoutJSON(a.musicEditor.Draft)
	if after == before || len(a.musicEditor.Undo) != 1 || !a.musicEditor.Draft.Enabled {
		t.Fatal("drag did not create one reversible edit", a.musicEditor)
	}
	if err := tt.Click("布局撤销"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if layoutJSON(a.musicEditor.Draft) != before || len(a.musicEditor.Draft.Elements) != 0 {
		t.Fatal("undo retained explicit placement or enabled state")
	}
	if err := tt.Click("布局重做"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if layoutJSON(a.musicEditor.Draft) != after {
		t.Fatal("redo lost dragged placement")
	}
	a.musicEditor.restoreSaved()
	if layoutJSON(a.musicEditor.Draft) != before {
		t.Fatal("restore saved retained omitted fields")
	}
}

func TestMusicLayoutDragHistoryIsBoundedAndBlockedWhileSaving(t *testing.T) {
	a := editorFixture(t)
	tt := ui.NewTester(a.View, 1200, 800)
	tt.Frame()
	e := a.musicEditor
	for i := 0; i < 90; i++ {
		element := musicElement{ID: 1, X: float64(24 + i%2*16), Y: 60}
		e.drag(element, 4, 0, true)
		e.drag(element, 0, 0, false)
	}
	if len(e.Undo) != 80 {
		t.Fatal("unbounded drag history", len(e.Undo))
	}
	e.Pending = true
	before := layoutJSON(e.Draft)
	e.change(func(l *musicLayout) { l.Enabled = !l.Enabled })
	e.drag(musicElement{ID: 1, X: 24, Y: 60}, 20, 20, true)
	e.history(false)
	if layoutJSON(e.Draft) != before {
		t.Fatal("draft changed while applying")
	}
}

func TestLayoutStyleEditEnablesCustomLayoutButExplicitDisableIsKept(t *testing.T) {
	a := editorFixture(t)
	ui.NewTester(a.View, 1200, 800).Frame()
	e := a.musicEditor
	e.change(func(l *musicLayout) { l.BarStyle = "Thin" })
	if !e.Draft.Enabled || e.Draft.BarStyle != "Thin" {
		t.Fatal("style change would not be applied by the island")
	}
	e.edit(func(l *musicLayout) { l.Enabled = false }, false)
	if e.Draft.Enabled {
		t.Fatal("cannot explicitly turn custom layout off")
	}
	e.restoreSaved()
	if layoutJSON(e.Draft) != e.Baseline {
		t.Fatal("restore saved re-enabled the draft")
	}
}

func TestLayoutThumbSelectionKeepsAValidNativeShape(t *testing.T) {
	layout := musicLayout{ThumbStyle: "Pill"}
	layout.selectThumb("Heart")
	if !layout.ThumbEnabled || layout.ThumbStyle != "Heart" {
		t.Fatal("choosing a shape must make it visible")
	}
	layout.selectThumb("None")
	if layout.ThumbEnabled || layout.ThumbStyle != "Heart" {
		t.Fatal("hiding the thumb must not store None as a shape")
	}
}

func TestLayoutStyleAndFullResetAreSeparateUndoableEdits(t *testing.T) {
	app := editorFixture(t)
	tester := ui.NewTester(app.View, 1200, 800)
	tester.Frame()
	editor := app.musicEditor
	editor.Tab = 4
	editor.change(func(layout *musicLayout) {
		layout.CoverSize = 72
		layout.BarStyle, layout.ThumbStyle = "Thin", "Heart"
		layout.ThumbEnabled, layout.ThumbSpin = true, true
	})
	app.Refresh()
	tester.Frame()
	click := func(label string) {
		t.Helper()
		if err := tester.Click(label); err != nil {
			t.Fatal(err)
		}
		tester.Frame()
	}
	click("选择细砂主题")
	if editor.Draft.TransportTheme != "Sand" {
		t.Fatal("theme preview did not edit the draft")
	}
	editor.Baseline = layoutJSON(editor.Draft)
	click("恢复默认样式")
	draft := editor.Draft
	if draft.TransportTheme != "Layered" || draft.BarStyle != "Normal" || draft.ThumbStyle != "Pill" || draft.ThumbEnabled || draft.ThumbSpin || draft.CoverSize != 72 || !draft.Enabled {
		t.Fatal("style reset changed geometry or retained overrides", draft)
	}
	click("布局恢复默认")
	if editor.Draft.Enabled || editor.Draft.CoverSize != 60 {
		t.Fatal("full reset did not return to preset", editor.Draft)
	}
	click("布局撤销")
	if layoutJSON(editor.Draft) != layoutJSON(draft) {
		t.Fatal("reset was not undoable")
	}
}

func TestLayoutInspectorUsesNativeGeometryInDesignCoordinates(t *testing.T) {
	e := musicEditor{Preview: &layoutPreviewFrame{Width: 500,
		Elements: []musicElement{{ID: 1, X: 50, Y: 40, W: 250, H: 24}}}}
	got := e.editorElements()[0]
	if got.X != 40 || got.Y != 40 || got.W != 200 || e.Preview.Elements[0].X != 50 {
		t.Fatalf("wrong translation from native to design coordinates: %+v", got)
	}
}
