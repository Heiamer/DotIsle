package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestTextScaleClamping(t *testing.T) {
	cases := []struct {
		in   float32
		want float32
	}{
		{0, 1},
		{-0.5, 1},
		{0.75, 1},
		{1.0, 1.0},
		{1.5, 1.5},
		{2.0, 2.0},
		{2.5, 2.0},
	}
	for _, tc := range cases {
		if got := clampTextScale(tc.in); got != tc.want {
			t.Fatalf("clampTextScale(%v) = %v, want %v", tc.in, got, tc.want)
		}
	}
}

func TestOverview60ResponsiveColumns(t *testing.T) {
	if got := overview60Columns(966, 1.0, 3); got != 3 {
		t.Fatalf("default width 100%% scale cols = %d, want 3", got)
	}
	if got := overview60Columns(720, 1.0, 3); got != 2 {
		t.Fatalf("medium width 100%% scale cols = %d, want 2", got)
	}
	if got := overview60Columns(480, 1.0, 3); got != 1 {
		t.Fatalf("narrow width 100%% scale cols = %d, want 1", got)
	}
	if got := overview60Columns(966, 2.0, 3); got != 1 {
		t.Fatalf("default width 200%% scale cols = %d, want 1", got)
	}
	if got := overview60Columns(966, 2.0, 2); got != 1 {
		t.Fatalf("default width 200%% scale 2-col group = %d, want 1", got)
	}
}

func TestShell60PagesReflowAt100And200TextScale(t *testing.T) {
	pages := []struct {
		name string
		page int
	}{
		{"overview", PageOverview60},
		{"island", PageIsland60},
		{"focus", PageFocus60},
		{"quota", PageQuota60},
	}
	viewports := []struct {
		name  string
		w, h  int
		scale float32
	}{
		{"default-100", WindowW60, WindowH60, 1.0},
		{"default-200", WindowW60, WindowH60, 2.0},
		{"narrow-100", 520, WindowH60, 1.0},
		{"narrow-200", 520, WindowH60, 2.0},
	}

	for _, pg := range pages {
		heights := map[string]float32{}
		for _, vp := range viewports {
			a := newTestApp(t)
			a.Shell60 = true
			a.Page = pg.page
			tt := ui.NewTester(a.View, vp.w, vp.h)
			tt.SetPreferences(ui.Preferences{TextScale: vp.scale})
			// Two frames let measured contentH settle into the scroll container.
			tt.Frame()
			tt.Frame()

			if a.Scroll[pg.page].MaxX > 0.5 {
				t.Fatalf("page=%s viewport=%s had horizontal overflow MaxX=%v", pg.name, vp.name, a.Scroll[pg.page].MaxX)
			}
			if a.contentH[pg.page] <= 0 {
				t.Fatalf("page=%s viewport=%s measured non-positive contentH=%v", pg.name, vp.name, a.contentH[pg.page])
			}
			heights[vp.name] = a.contentH[pg.page]
		}
		if heights["default-200"] <= heights["default-100"] {
			t.Fatalf("page=%s expected 200%% text scale contentH (%v) > 100%% (%v)", pg.name, heights["default-200"], heights["default-100"])
		}
		if heights["narrow-100"] < heights["default-100"] {
			t.Fatalf("page=%s expected narrow viewport contentH (%v) >= default (%v)", pg.name, heights["narrow-100"], heights["default-100"])
		}
	}
}

func TestSettingsPanelReflowAt100And200TextScale(t *testing.T) {
	for _, vp := range []struct {
		name  string
		w, h  int
		scale float32
	}{
		{"default-100", WindowW60, WindowH60, 1.0},
		{"default-200", WindowW60, WindowH60, 2.0},
		{"narrow-100", 520, WindowH60, 1.0},
		{"narrow-200", 520, WindowH60, 2.0},
	} {
		a := newTestApp(t)
		a.Shell60 = true
		a.openSettings(TabRoot)
		tt := ui.NewTester(a.View, vp.w, vp.h)
		tt.SetPreferences(ui.Preferences{TextScale: vp.scale})
		tt.Frame()
		tt.Frame()
		if a.settingsPanel.scroll.MaxX > 0.5 {
			t.Fatalf("settings panel viewport=%s had horizontal overflow MaxX=%v", vp.name, a.settingsPanel.scroll.MaxX)
		}
		if a.settingsPanel.bodyHeight <= 0 {
			t.Fatalf("settings panel viewport=%s measured non-positive bodyHeight=%v", vp.name, a.settingsPanel.bodyHeight)
		}
	}
}
