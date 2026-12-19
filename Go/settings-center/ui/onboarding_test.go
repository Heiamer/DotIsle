package ui

import (
	"path/filepath"
	"testing"

	"dotisle/settings/prefs"
	"github.com/egoist/mygo/ui"
)

func TestFreshInstallShowsOverviewWithZeroBlockingModals(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	a.EnableCityPrompt = true
	a.Connected = true
	a.State = map[string]any{
		"version": "1.0.0",
		"settings": map[string]any{
			"WeatherCity":             "",
			"GesturePracticeSeen":     false,
			"StartupSignatureEnabled": false,
		},
	}
	a.BeginCenterVisit()

	tt := ui.NewTester(a.View, 1220, 800)
	tt.Frame()

	if a.gestureTutorial != nil {
		t.Fatal("fresh install unexpectedly opened gesture tutorial modal")
	}
	if a.updateNotes != nil {
		t.Fatal("fresh install unexpectedly opened release notes modal")
	}
	if a.cityPrompt != nil {
		t.Fatal("fresh install unexpectedly opened weather city modal")
	}
	if !tt.HasText("快速上手") || !tt.HasText("点击或悬停展开胶囊") || !tt.HasText("滚轮切换多活动卡片") || !tt.HasText("右键隐藏，点击顶部蓝色边条恢复") {
		t.Fatal("Quick Start banner missing expected gesture tips")
	}
	receipt := prefs.ReadReleaseNotesReceipt(filepath.Join(a.Data, "center-release-notes.json"))
	if receipt.Version != "1.0.0" {
		t.Fatalf("fresh install did not seed release notes receipt: got %q", receipt.Version)
	}
}

func TestReleaseNotesOpensOnlyOnUpgrade(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	a.Connected = true
	a.State = map[string]any{"version": "1.1.0", "settings": map[string]any{"StartupSignatureEnabled": false}}
	if err := prefs.SaveReleaseNotesReceipt(filepath.Join(a.Data, "center-release-notes.json"), "1.0.0"); err != nil {
		t.Fatal(err)
	}
	a.BeginCenterVisit()

	tt := ui.NewTester(a.View, 1200, 800)
	tt.Frame()
	if a.updateNotes == nil || a.updateNotes.version != "1.1.0" {
		t.Fatalf("upgrade from 1.0.0 to 1.1.0 did not open release notes: %+v", a.updateNotes)
	}
}

func TestQuickStartBannerLaunchesPracticeAndDismissesPermanently(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	a.Connected = true
	a.BeginCenterVisit()

	tt := ui.NewTester(a.View, 1220, 800)
	tt.Frame()

	if err := tt.Click("练习手势"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if a.gestureTutorial == nil {
		t.Fatal("Quick Start practice button did not open gesture tutorial")
	}
	if a.gestureTutorial.mandatory {
		t.Fatal("gesture tutorial must not be mandatory")
	}

	// Dismissing via Escape or close button must close cleanly and not re-open on next visit.
	if err := tt.Click("关闭手势教程"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if a.gestureTutorial != nil {
		t.Fatal("close button did not dismiss gesture tutorial")
	}
	a.BeginCenterVisit()
	tt.Frame()
	if a.gestureTutorial != nil {
		t.Fatal("gesture tutorial unexpectedly re-opened on next visit")
	}

	if err := tt.Click("不再提示"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if !a.layout.QuickStartDismissed || tt.HasText("快速上手") {
		t.Fatal("Quick Start banner did not dismiss")
	}
	saved, err := prefs.LoadCenterLayout(filepath.Join(a.Data, "center-layout.json"))
	if err != nil || !saved.QuickStartDismissed {
		t.Fatalf("Quick Start dismissal did not persist: %+v %v", saved, err)
	}
}
