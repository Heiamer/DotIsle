package ui

import (
	"math"
	"os"
	"testing"
	"time"

	"dotisle/settings/prefs"
	"github.com/egoist/mygo/ui"
)

func TestUnavailableNativeMicaUsesOpaqueFallback(t *testing.T) {
	a := newTestApp(t)
	a.backdropChecked = true
	a.backdropMica = false
	active := true
	tt := ui.NewTester(func(c *ui.Context) { active = a.materialActive(c) }, 200, 120)
	tt.SetVibrancy(true)
	tt.Frame()
	if active {
		t.Fatal("unsupported DWM backdrop left the page transparent")
	}
}

func TestDeckShellsRemainSeparatedAtIntermediatePhases(t *testing.T) {
	for i := 0; i <= 100; i++ {
		phase := float64(i) / 100
		y, h := deckGeometry(-phase, 430)
		nextY, _ := deckGeometry(1-phase, 430)
		if math.Abs(nextY-y-float64(h)-deckGap) > .001 {
			t.Fatalf("shells intersect at phase %.2f: bottom=%v next=%v", phase, y+float64(h), nextY)
		}
	}
}

// This measures view construction separately from the software renderer.
// GPU presentation and display cadence must be measured in the native preview.
func TestDeckInteractionProfile(t *testing.T) {
	if os.Getenv("DOTISLE_PROFILE_UI") == "" {
		t.Skip("explicit profiling only")
	}
	RegisterFonts()
	a := newTestApp(t)
	a.overview.loaded = true
	a.overview.config = prefs.DefaultOverview()
	a.overview.config.View = "scroll"
	deckPos, deckTarget, deckDragY, deckSpringIdle = 0, 0, 0, true
	defer func() { deckPos, deckTarget, deckDragY, deckSpringIdle = 0, 0, 0, true }()
	builds, buildTime := 0, time.Duration(0)
	tt := ui.NewTester(func(c *ui.Context) {
		start := time.Now()
		a.View(c)
		buildTime += time.Since(start)
		builds++
	}, 1200, 800)
	builds, buildTime = 0, 0
	start := time.Now()
	for i := 0; i < 120; i++ {
		if i%30 == 0 {
			a.deckTo(deckTarget+deckStep, false)
		}
		tt.Advance(time.Second / 120)
		tt.Frame()
	}
	t.Logf("DECK_PROFILE builds=%d build_us=%.1f software_frame_ms=%.2f", builds,
		float64(buildTime.Microseconds())/float64(builds), float64(time.Since(start).Microseconds())/120000)
}
