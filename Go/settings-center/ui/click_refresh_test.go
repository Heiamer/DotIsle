package ui

import (
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

func TestClickReleaseAndCancel(t *testing.T) {
	a, tt := navigationTester60(t)
	a.showIslandGroup60(islandMotionStage60, 0)
	a.Connected = true
	calls := 0
	a.onCommand = func(name string, body any) {
		if name != "update" || body.(map[string]any)["key"] != "LyricWordMotion" {
			t.Fatalf("unexpected command %s", name)
		}
		calls++
	}
	a.Refresh()
	tt.Frame()
	a.Scroll[PageIsland60].ScrollTo(0, 280)
	tt.Frame()
	for _, action := range []string{"cancel", "outside", "blur", "release", "release", "release"} {
		r, found := tt.Find("下一个逐字动效")
		if !found {
			t.Fatal("missing control")
		}
		p := ui.Point{X: r.X + r.W/2, Y: r.Y + r.H/2}
		want := calls
		tt.Press(p, 0)
		for range 6 {
			a.Refresh()
			tt.Frame()
		}
		if calls != want {
			t.Fatal("fired before release")
		}
		switch action {
		case "cancel":
			tt.CancelPress()
		case "outside":
			tt.Release(ui.Point{X: 4, Y: 4})
		case "blur":
			tt.SetFocused(false)
			tt.SetFocused(true)
		default:
			want++
			tt.Release(p)
		}
		tt.Frame()
		if calls != want || a.clickGuard.pending {
			t.Fatalf("%s: sent=%d want=%d pending=%t", action, calls, want, a.clickGuard.pending)
		}
	}
}

// A physical press and release are separated by render ticks and IPC packets.
// Tester.Click batches both edges and cannot catch a lost target between them.
func TestClickAcrossRefresh(t *testing.T) {
	for _, label := range []string{"灵动岛", "逐字高亮", "功能中心", "下一个逐字动效", "展开"} {
		t.Run(label, func(t *testing.T) {
			a, tt := navigationTester60(t)
			tt.SetPreferences(ui.Preferences{TextScale: 1})
			if label == "展开" {
				a.navigate(PageIsland60)
			} else if label == "逐字高亮" || label == "下一个逐字动效" {
				a.showIslandGroup60(islandMotionStage60, 0)
			}
			tt.Frame()
			if label == "下一个逐字动效" {
				a.Scroll[PageIsland60].ScrollTo(0, 280)
				tt.Frame()
			}
			tt.Advance(time.Second)
			tt.Frame()
			r, ok := tt.Find(label)
			if label == "逐字高亮" {
				switchNode, found := tt.AccessByRole(ui.RoleButton, label)
				t.Logf("caption %v switch %v", r, switchNode.Bounds)
				r, ok = switchNode.Bounds, found
			}
			if !ok {
				t.Fatal("missing button", label)
			}
			p := ui.Point{X: r.X + r.W/2, Y: r.Y + r.H/2}
			tt.Press(p, 0)
			for range 5 {
				a.Refresh()
				tt.Frame()
			}
			tt.Release(p)
			tt.Frame()
			var hit bool
			switch label {
			case "灵动岛", "打开灵动岛设置":
				hit = a.Page == PageIsland60
			case "功能中心":
				hit = a.Page == PageModules60
			case "逐字高亮":
				hit = a.musicStage.demo[0] != nil
			case "下一个逐字动效":
				hit = a.musicStage.wordPreview == "Bounce"
			case "展开":
				hit = a.islandPreview60 == 2
			}
			if !hit {
				t.Error("first click lost across 5 frames:", label)
			}
		})
	}
}
