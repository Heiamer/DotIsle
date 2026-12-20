//go:build windows

package ui

import (
	"os"
	"path/filepath"
	"testing"

	"dotisle/settings/i18n"
)

// TestMain pins the default test locale to zh-CN so all existing UI regression
// tests remain deterministic regardless of the host Windows runner's UI locale
// (e.g. en-US on GitHub Actions windows-latest). Localization tests below
// explicitly switch to en-US and restore zh-CN via t.Cleanup.
func TestMain(m *testing.M) {
	if wd, err := os.Getwd(); err == nil {
		dir := wd
		for i := 0; i < 6; i++ {
			if _, statErr := os.Stat(filepath.Join(dir, "Assets", "Locales", "zh-CN.json")); statErr == nil {
				i18n.Init(dir, i18n.LangZhCN)
				break
			}
			parent := filepath.Dir(dir)
			if parent == dir {
				break
			}
			dir = parent
		}
	}
	os.Exit(m.Run())
}

func TestLocalizationLiveSwitchUpdatesNavAndWidgets(t *testing.T) {
	t.Cleanup(func() {
		i18n.SetLanguage(i18n.LangZhCN)
	})

	if len(Pages) != len(pageNavKeys) {
		t.Fatalf("len(Pages) = %d, len(pageNavKeys) = %d; must match", len(Pages), len(pageNavKeys))
	}
	if len(Pages60) != len(page60NavKeys) || len(Pages60) != len(pages60Routes) {
		t.Fatalf("len(Pages60) = %d, len(page60NavKeys) = %d, len(pages60Routes) = %d; must match",
			len(Pages60), len(page60NavKeys), len(pages60Routes))
	}

	i18n.SetLanguage(i18n.LangEnUS)
	if Pages[PageHome] != "Overview" {
		t.Fatalf("Pages[PageHome] in en-US = %q, want Overview", Pages[PageHome])
	}
	if Pages[PagePlugins] != "Plugins" {
		t.Fatalf("Pages[PagePlugins] in en-US = %q, want Plugins", Pages[PagePlugins])
	}
	if Pages60[1] != "Dynamic Island" {
		t.Fatalf("Pages60[1] in en-US = %q, want Dynamic Island", Pages60[1])
	}
	if Pages60[4] != "Settings" {
		t.Fatalf("Pages60[4] in en-US = %q, want Settings", Pages60[4])
	}
	if got := widgetKindLabel("clock"); got != "Clock" {
		t.Fatalf("widgetKindLabel(clock) in en-US = %q, want Clock", got)
	}
	if got := widgetKindLabel("pomodoro"); got != "Pomodoro" {
		t.Fatalf("widgetKindLabel(pomodoro) in en-US = %q, want Pomodoro", got)
	}

	// English search query should find the Window / Language settings group.
	hits := searchSettings("language", nil)
	if len(hits) == 0 {
		t.Fatal("searchSettings(\"language\", nil) returned no results")
	}

	// textWidth60 should measure the translated English string, not the raw Chinese key.
	if got, want := textWidth60("设置", 14), textWidth60("Settings", 14); got != want {
		t.Fatalf("textWidth60(\"设置\", 14) in en-US = %v, want %v (\"Settings\")", got, want)
	}

	i18n.SetLanguage(i18n.LangZhCN)
	if Pages[PageHome] != "概览" {
		t.Fatalf("Pages[PageHome] after restoring zh-CN = %q, want 概览", Pages[PageHome])
	}
	if got := widgetKindLabel("clock"); got != "时钟" {
		t.Fatalf("widgetKindLabel(clock) in zh-CN = %q, want 时钟", got)
	}
}
