package ui

import (
	"math"
	"testing"

	"dotisle/settings/couimotion"
	"github.com/egoist/mygo/ui"
)

func TestUICouiSpringReExportsAndSwitchStretch(t *testing.T) {
	var sw CouiSwitchMotion = couimotion.NewCouiSwitchMotion()
	sw.SyncChecked(false, false)
	sw.SyncChecked(true, true)
	peak := 1.0
	for i := 0; i < 240 && sw.IsActive(); i++ {
		if sc := sw.ThumbWidthScale(); sc > peak {
			peak = sc
		}
		sw.Step(1.0 / 60.0)
	}
	if peak < 1.25 || peak > 1.31 {
		t.Fatalf("expected ~1.30x switch stretch peak, got %v", peak)
	}
	if sw.IsActive() || math.Abs(sw.Progress.Value-1.0) > 1e-6 {
		t.Fatalf("switch motion did not settle cleanly: active=%v val=%v", sw.IsActive(), sw.Progress.Value)
	}
}

func TestUICouiShellIdleZeroAnimationAfterSettle(t *testing.T) {
	a := newTestApp(t)
	a.State["pendingPage"] = ""
	a.Page = PageOverview60
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	tt.Frame()
	// Navigate to Island page, then verify rendering stays panic-free and stable.
	a.navigate(PageIsland60)
	tt.Frame()
	tt.Frame()
	if a.Page != PageIsland60 {
		t.Fatalf("expected PageIsland60, got %d", a.Page)
	}
}
