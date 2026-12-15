package ui

import (
	"path/filepath"
	"testing"

	"dotisle/settings/prefs"
)

func shell60PluginApp(t *testing.T) *App {
	t.Helper()
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	a.State["pendingPage"] = ""
	a.State["plugins"] = []any{map[string]any{
		"id":      "example.hello",
		"name":    "你好，积木",
		"enabled": true,
		"views": map[string]any{
			"overview": []any{map[string]any{"kind": "metric", "text": "42", "label": "已运行秒数"}},
		},
	}}
	return a
}

func TestAddPluginCardUpdatesShell60LayoutAndPersists(t *testing.T) {
	a := shell60PluginApp(t)
	key := "plugin:example.hello"
	a.addPluginCard("example.hello")
	if !containsString(a.layout.OverviewCards, key) {
		t.Fatalf("active layout missing plugin card: %v", a.layout.OverviewCards)
	}
	if !containsString(a.visibleCards60(), key) {
		t.Fatalf("visibleCards60 missing plugin card: %v", a.visibleCards60())
	}
	layout, err := prefs.LoadCenterLayout(filepath.Join(a.Data, "center-layout.json"))
	if err != nil || !containsString(layout.OverviewCards, key) {
		t.Fatalf("persisted layout missing plugin card: %+v, %v", layout, err)
	}
	legacy, err := prefs.LoadOverview(filepath.Join(a.Data, "center-overview.json"))
	if err != nil || !containsString(legacy.Cards, key) {
		t.Fatalf("legacy overview missing plugin card: %+v, %v", legacy, err)
	}

	visibleBefore := append([]string{}, a.visibleCards60()...)
	a.addPluginCard("example.hello")
	if occurrences := countString(a.layout.OverviewCards, key); occurrences != 1 {
		t.Fatalf("duplicate add produced %d entries: %v", occurrences, a.layout.OverviewCards)
	}
	if got := a.visibleCards60(); !equalStrings(got, visibleBefore) {
		t.Fatalf("duplicate add changed visible cards: %v -> %v", visibleBefore, got)
	}

	reloaded := &App{Prefs: prefs.Default(), Data: a.Data, Shell60: true, Page: PageOverview60, State: a.State, Connected: true, SettingsTab: TabRoot}
	reloaded.loadOverview()
	reloaded.loadCenterLayout()
	if !containsString(reloaded.visibleCards60(), key) {
		t.Fatalf("reloaded visibleCards60 missing plugin card: %v", reloaded.visibleCards60())
	}

	reloaded.layoutDraft60 = removeString(reloaded.visibleCards60(), key)
	reloaded.commitLayout60()
	if containsString(reloaded.layout.OverviewCards, key) || containsString(reloaded.visibleCards60(), key) {
		t.Fatalf("removed plugin card still present: %v / %v", reloaded.layout.OverviewCards, reloaded.visibleCards60())
	}
	legacy, err = prefs.LoadOverview(filepath.Join(a.Data, "center-overview.json"))
	if err != nil || containsString(legacy.Cards, key) {
		t.Fatalf("legacy overview kept removed plugin card: %+v, %v", legacy, err)
	}

	reloaded.addPluginCard("example.hello")
	if !containsString(reloaded.layout.OverviewCards, key) || !containsString(reloaded.visibleCards60(), key) {
		t.Fatalf("re-adding plugin card failed: %v / %v", reloaded.layout.OverviewCards, reloaded.visibleCards60())
	}
}

func TestAddQuotaCardUpdatesShell60Layout(t *testing.T) {
	a := shell60PluginApp(t)
	a.addQuotaOverviewCard()
	if !containsString(a.layout.OverviewCards, "aiQuota") || !containsString(a.visibleCards60(), "aiQuota") {
		t.Fatalf("quota card missing from active layout: %v / %v", a.layout.OverviewCards, a.visibleCards60())
	}
	a.addQuotaOverviewCard()
	if occurrences := countString(a.layout.OverviewCards, "aiQuota"); occurrences != 1 {
		t.Fatalf("duplicate quota add produced %d entries: %v", occurrences, a.layout.OverviewCards)
	}
	legacy, err := prefs.LoadOverview(filepath.Join(a.Data, "center-overview.json"))
	if err != nil || !containsString(legacy.Cards, "aiQuota") {
		t.Fatalf("legacy overview missing quota card: %+v, %v", legacy, err)
	}
}

func TestOverviewScrollPluginSyncsShell60Layout(t *testing.T) {
	a := shell60PluginApp(t)
	a.setOverviewScrollPlugin(true)
	if a.layout.OverviewView != "scroll" || a.homeView60 != 1 {
		t.Fatalf("enabling scroll view did not update layout: %q / %d", a.layout.OverviewView, a.homeView60)
	}
	layout, err := prefs.LoadCenterLayout(filepath.Join(a.Data, "center-layout.json"))
	if err != nil || layout.OverviewView != "scroll" {
		t.Fatalf("persisted layout view = %+v, %v", layout, err)
	}
	a.setOverviewScrollPlugin(false)
	if a.layout.OverviewView != "cards" || a.homeView60 != 0 {
		t.Fatalf("disabling scroll view did not update layout: %q / %d", a.layout.OverviewView, a.homeView60)
	}
}

func countString(items []string, value string) int {
	count := 0
	for _, item := range items {
		if item == value {
			count++
		}
	}
	return count
}

func equalStrings(a, b []string) bool {
	if len(a) != len(b) {
		return false
	}
	for i := range a {
		if a[i] != b[i] {
			return false
		}
	}
	return true
}
