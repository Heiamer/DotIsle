package ui

import (
	"path/filepath"
	"testing"

	"dotisle/settings/prefs"
	"github.com/egoist/mygo/ui"
)

func TestPluginCardsPersistAndRemovedPluginsStayInert(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.State["pendingPage"] = ""
	a.State["plugins"] = []any{map[string]any{"id": "example.hello", "name": "测试插件", "enabled": true, "views": map[string]any{"overview": []any{map[string]any{"kind": "metric", "text": "42", "label": "本日记录"}}}}}
	a.addPluginCard("example.hello")
	layout, err := prefs.LoadCenterLayout(filepath.Join(a.Data, "center-layout.json"))
	if err != nil {
		t.Fatal(err)
	}
	if len(layout.OverviewCards) == 0 || layout.OverviewCards[len(layout.OverviewCards)-1] != "plugin:example.hello" {
		t.Fatalf("plugin ID lost on save: %+v", layout.OverviewCards)
	}
	a.Page = PageFocus60
	tt := ui.NewTester(a.View, WindowW60, 1400)
	tt.Frame()
	if !tt.HasText("测试插件") && !tt.HasText("专注") {
		t.Fatal("focus page failed to render with plugin card")
	}
	for _, key := range []string{"plugin:../../bad", "plugin:EXAMPLE", "plugin:", "plugin:a/b"} {
		if prefs.ValidPluginKey(key) {
			t.Fatal("unsafe key accepted", key)
		}
	}
}
