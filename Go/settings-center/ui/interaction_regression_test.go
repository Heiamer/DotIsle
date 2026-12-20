package ui

import (
	"fmt"
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestLongListsRemainReachable(t *testing.T) {
	a := newTestApp(t)
	history := []any{}
	for i := 0; i < 500; i++ {
		history = append(history, map[string]any{"id": fmt.Sprint(i), "title": fmt.Sprint("通知", i), "kind": "notice"})
	}
	a.State["notificationHistory"] = history
	a.Page = PageNotifications
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	if tt.HasText("通知499") {
		t.Fatal("offscreen notification was built")
	}
	tt.Scroll(800, 500, 0, 100000)
	tt.Frame()
	if !tt.HasText("通知499") || tt.HasText("通知0") {
		t.Fatal("notification viewport did not reach its final row")
	}
}
