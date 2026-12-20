package ui

import (
	"dotisle/settings/prefs"
	"github.com/egoist/mygo/ui"
	"image/png"
	"os"
	"path/filepath"
	"testing"
	"time"
)

func TestPluginSurfaceCaptures(t *testing.T) {
	out := os.Getenv("DOTISLE_DESIGN_CAPTURE")
	if out == "" {
		t.Skip("capture requested explicitly")
	}
	RegisterFonts()
	a := newTestApp(t)
	a.State["pendingPage"] = ""
	a.State["plugins"] = []any{map[string]any{"id": "example.hello", "name": "你好，积木", "version": "1.0.0", "description": "一个插件，连接灵动岛、概览和桌面。", "enabled": true, "views": map[string]any{
		"island":   []any{map[string]any{"kind": "text", "text": "你好，点屿"}},
		"overview": []any{map[string]any{"kind": "metric", "text": "42", "label": "已运行秒数"}, map[string]any{"kind": "progress", "label": "今日进度", "value": float64(.42)}},
		"desktop":  []any{map[string]any{"kind": "text", "text": "桌面上的一块积木"}},
	}}}
	a.addPluginCard("example.hello")
	if err := os.MkdirAll(out, 0755); err != nil {
		t.Fatal(err)
	}
	for _, tc := range []struct {
		name string
		page int
	}{{"plugin-manager", PagePlugins}, {"plugin-overview", PageHome}} {
		a.Page = tc.page
		if tc.page == PageHome {
			a.overview.config.Cards = []string{"plugin:example.hello"}
		}
		tt := ui.NewTester(a.View, 1200, 800)
		tt.Frame()
		tt.Advance(time.Second)
		f, err := os.Create(filepath.Join(out, tc.name+".png"))
		if err != nil {
			t.Fatal(err)
		}
		err = png.Encode(f, tt.Image())
		closeErr := f.Close()
		if err != nil {
			t.Fatal(err)
		}
		if closeErr != nil {
			t.Fatal(closeErr)
		}
	}
}

func TestPluginCardsPersistAndRemovedPluginsStayInert(t *testing.T) {
	a := newTestApp(t)
	a.State["pendingPage"] = ""
	a.State["plugins"] = []any{map[string]any{"id": "example.hello", "name": "测试插件", "enabled": true, "views": map[string]any{"overview": []any{map[string]any{"kind": "metric", "text": "42", "label": "本日记录"}}}}}
	a.addPluginCard("example.hello")
	p, err := prefs.LoadCenterLayout(filepath.Join(a.Data, "center-layout.json"))
	if err != nil {
		t.Fatal(err)
	}
	if len(p.OverviewCards) == 0 || p.OverviewCards[len(p.OverviewCards)-1] != "plugin:example.hello" {
		t.Fatal("plugin ID lost on save")
	}
	a.layoutLoaded = true
	a.layout.OverviewCards = []string{"plugin:example.hello"}
	tt := ui.NewTester(a.View, 1200, 800)
	tt.Frame()
	if !tt.HasText("42") {
		t.Fatal("plugin blocks were not rendered")
	}
	a.State["plugins"] = []any{}
	tt.Frame()
	if tt.HasText("42") {
		t.Fatal("removed plugin is still live")
	}
	inert := ui.NewTester(func(c *ui.Context) {
		a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
		a.pluginCard(c, overviewRect{"plugin:example.hello", 0, 0, 360, 260})
	}, 400, 300)
	inert.Frame()
	if !inert.HasText("插件未启用或已移除") {
		t.Fatal("removed plugin card did not render inert state")
	}
	a.Page = PagePlugins
	tt.Frame()
	if _, ok := tt.Find("安装插件"); !ok {
		t.Fatal("plugin manager missing")
	}
	for _, key := range []string{"plugin:../../bad", "plugin:EXAMPLE", "plugin:", "plugin:a/b"} {
		if prefs.ValidPluginKey(key) {
			t.Fatal("unsafe key accepted", key)
		}
	}
}

func TestAppSpringReversalKeepsPositionAndVelocity(t *testing.T) {
	now := time.Unix(1, 0)
	s := appSpring{}
	s.jump(0, now)
	s.sample(now, 1, 380, .82, false)
	now = now.Add(60 * time.Millisecond)
	s.sample(now, 1, 380, .82, false)
	before, velocity := s.value, s.velocity
	s.sample(now, 0, 380, .82, false)
	if s.value != before || s.velocity != velocity {
		t.Fatal("retarget discarded physical state")
	}
	s.sample(now.Add(time.Second), 0, 380, .82, false)
	if !s.settled() {
		t.Fatal("reversal kept scheduling frames")
	}
}

func TestPluginEmptyStateOpensInstalledExamplesFolder(t *testing.T) {
	a := newTestApp(t)
	a.State["pendingPage"] = ""
	a.State["plugins"] = []any{}
	a.Page = PagePlugins
	root := t.TempDir()
	helloDir := filepath.Join(root, "Examples", "hello")
	if err := os.MkdirAll(helloDir, 0o755); err != nil {
		t.Fatal(err)
	}
	a.examplesBaseDir = root
	var opened string
	a.openExternal = func(target string) error {
		opened = target
		return nil
	}
	tt := ui.NewTester(a.View, 1200, 900)
	tt.Frame()
	if !tt.HasText("内附示例：Examples/hello") {
		t.Fatal("plugin empty state did not display Examples/hello")
	}
	if r, ok := tt.Find("打开示例目录"); ok && r.Y+r.H > 900 {
		a.Scroll[PagePlugins].Y = max(float32(0), r.Y-400)
		tt.Frame()
	}
	if err := tt.Click("打开示例目录"); err != nil {
		t.Fatalf("click open examples folder: %v", err)
	}
	if opened != helloDir {
		t.Fatalf("opened dir = %q, want %q", opened, helloDir)
	}
}
