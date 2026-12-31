package ui

import (
	"fmt"
	"testing"

	"github.com/egoist/mygo/ui"
)

// manyPlugins60 makes the plugin list taller than the window.
func manyPlugins60() []any {
	plugins := make([]any, 16)
	for i := range plugins {
		plugins[i] = map[string]any{"id": fmt.Sprintf("plugin-%d", i), "name": fmt.Sprintf("示例 %d", i), "enabled": true}
	}
	return plugins
}

func TestSettingsScroll60Routes(t *testing.T) {
	for _, tc := range []struct {
		name     string
		from, to uint8
	}{
		{"general-to-extensions", 4, tabExtensions},
		{"extensions-to-general", tabExtensions, 4},
		{"general-return", 4, 4},
		{"extensions-return", tabExtensions, tabExtensions},
	} {
		t.Run(tc.name, func(t *testing.T) {
			a, tt := navigationTester60(t)
			a.State["plugins"] = manyPlugins60()
			a.general60.dailyOpen, a.general60.backupOpen = true, true
			a.openSettings(tc.from)
			tt.Frame()
			tt.Frame()
			scroll := &a.Scroll[PageSettings]
			y := scroll.MaxY()
			if tc.from == 4 && tc.to == 4 {
				y /= 2
			}
			scroll.ScrollTo(0, y)
			tt.Frame()
			if y <= 0 || scroll.Y() != y {
				t.Fatalf("expected a scrolled source, y=%v want %v", scroll.Y(), y)
			}
			check := func(tab uint8, want float32) {
				t.Helper()
				tt.Frame()
				tt.Frame()
				if a.Page != PageSettings || a.SettingsTab != tab || scroll.Y() != want {
					t.Fatalf("page=%d tab=%d y=%v max=%v, want settings tab=%d y=%v", a.Page, a.SettingsTab, scroll.Y(), scroll.MaxY(), tab, want)
				}
			}
			a.Refresh()
			check(tc.from, y)
			a.openSettings(TabRoot)
			check(tc.from, y)
			if tc.from == 4 {
				a.openSettings(244) // Legacy alias for the same leaf.
				check(4, y)
			}
			if err := tt.Click("功能中心"); err != nil {
				t.Fatal(err)
			}
			tt.Frame()
			if a.Page != PageModules60 {
				t.Fatal("feature hub did not open")
			}
			if tc.to == 4 {
				if err := tt.Click("通用设置"); err != nil {
					t.Fatal(err)
				}
			} else {
				for _, module := range a.hubModulesCatalog() {
					if module.id == "plugins" {
						module.openAction(a)
						break
					}
				}
			}
			if tc.from == tc.to {
				check(tc.to, y)
				return
			}
			check(tc.to, 0)
			idx, _ := settingLocation(tc.to)
			node, ok := tt.AccessByRole(ui.RoleButton, "设置分类 "+settingsCategories[idx].name)
			if !ok || node.Bounds.H <= 0 || node.Bounds.Y < couiDesktopTopH {
				t.Fatalf("destination category hidden: %+v", node.Bounds)
			}
		})
	}
}

func TestSettingsScroll60Search(t *testing.T) {
	a, tt := navigationTester60(t)
	a.State["plugins"] = manyPlugins60()
	a.general60.dailyOpen, a.general60.backupOpen = true, true
	a.openSettings(4)
	tt.Frame()
	tt.Frame()
	scroll := &a.Scroll[PageSettings]
	bottom := scroll.MaxY()
	scroll.ScrollTo(0, bottom)
	tt.Frame()
	if scroll.Y() <= 0 {
		t.Fatal("general settings did not scroll")
	}
	if err := tt.Click("搜索功能与设置"); err != nil {
		t.Fatal(err)
	}
	tt.Type("轻量插件卡片")
	tt.Frame()
	if err := tt.Click("轻量插件卡片"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	tt.Frame()
	if a.Page != PageSettings || a.SettingsTab != tabExtensions || a.topSearchQuery20 != "" || scroll.Y() != 0 {
		t.Fatalf("search destination page=%d tab=%d y=%v query=%q", a.Page, a.SettingsTab, scroll.Y(), a.topSearchQuery20)
	}
	// A search target may request a specific position after opening its leaf.
	a.openSettingsSearchMatch(4)
	target := min(bottom, scroll.MaxY()) / 2
	scroll.ScrollTo(0, target)
	tt.Frame()
	tt.Frame()
	if a.SettingsTab != 4 || target <= 0 || scroll.Y() != target {
		t.Fatalf("explicit search position lost: tab=%d y=%v want %v", a.SettingsTab, scroll.Y(), target)
	}
}
