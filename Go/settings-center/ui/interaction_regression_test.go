package ui

import (
	"fmt"
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestLongListsRemainReachable(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	history := []any{}
	for i := 0; i < 500; i++ {
		history = append(history, map[string]any{"id": fmt.Sprint(i), "title": fmt.Sprint("通知", i), "kind": "notice"})
	}
	a.State["notificationHistory"] = history
	a.Page = PageNotifications
	tt := ui.NewTester(a.View, 1200, 800)
	tt.Frame()
	if tt.HasText("通知499") {
		t.Fatal("offscreen notification was built")
	}
	tt.Scroll(ui.Point{X: 800, Y: 500}, 0, 100000)
	tt.Frame()
	if !tt.HasText("通知499") || tt.HasText("通知0") {
		t.Fatal("notification viewport did not reach its final row")
	}
}

func TestDeckMotionSettlesAndHonorsReducedMotion(t *testing.T) {
	t.Skip("滚动视图已按产品决策彻底移除")
}
