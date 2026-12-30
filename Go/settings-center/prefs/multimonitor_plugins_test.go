package prefs

import (
	"strings"
	"testing"
	"unicode/utf8"
)

func TestMultiMonitorAndPluginCardsSanitization(t *testing.T) {
	// 1. UTF-8 多字节 DisplayID 截断不能产生非法 UTF-8
	longChinese := strings.Repeat("副屏显示器", 80) // > 256 bytes
	mm := SanitizeMultiMonitor(MultiMonitorSettings{
		Enabled:                  true,
		RoutingMode:              "active_monitor",
		PerMonitorFullscreenHide: true,
		EnabledDisplays:          []string{longChinese, "  DISPLAY2  ", "display2", ""},
	})
	if mm.RoutingMode != "ActiveMonitor" {
		t.Fatalf("expected ActiveMonitor, got %q", mm.RoutingMode)
	}
	if len(mm.EnabledDisplays) != 2 {
		t.Fatalf("expected 2 deduplicated displays, got %v", mm.EnabledDisplays)
	}
	if !utf8.ValidString(mm.EnabledDisplays[0]) || len(mm.EnabledDisplays[0]) > MaxDisplayIDLength {
		t.Fatalf("truncated UTF-8 DisplayID invalid or oversized: len=%d valid=%v", len(mm.EnabledDisplays[0]), utf8.ValidString(mm.EnabledDisplays[0]))
	}

	// 2. 插件目录安全边界：拦截系统目录、路径穿越、UNC 与 NTFS ADS
	badDirs := []string{
		`C:\Windows\System32`,
		`C:\Windows\SysWOW64\drivers`,
		`..\escape`,
		`\\server\share`,
		`C:\Plugins\foo:ads`,
	}
	for _, bad := range badDirs {
		if IsSafePluginDirectory(bad) {
			t.Fatalf("expected unsafe plugin dir to be rejected: %q", bad)
		}
	}
	if !IsSafePluginDirectory(`C:\Users\miku\插件卡片`) {
		t.Fatal("expected valid Chinese plugin dir to be accepted")
	}

	pc := SanitizePluginCards(PluginCardsSettings{
		Enabled:           true,
		Directory:         `C:\Windows\System32`,
		MaxCards:          999,
		RefreshIntervalMs: 10,
	})
	if pc.Directory != "" || pc.MaxCards != MaxPluginCardsLimit || pc.RefreshIntervalMs != MinPluginRefreshMs {
		t.Fatalf("unexpected sanitized plugin cards: %+v", pc)
	}
}

func TestCursorMonitorAndFullscreenAllowlist(t *testing.T) {
	if got := NormalizeRoutingMode("cursor_monitor"); got != "CursorMonitor" {
		t.Fatalf("expected CursorMonitor, got %q", got)
	}
	if got := NormalizeRoutingMode("CursorMonitor"); got != "CursorMonitor" {
		t.Fatalf("expected CursorMonitor, got %q", got)
	}

	got := SanitizeFullscreenAllowedProcesses([]string{
		` C:\Program Files\Edge\MSEdge.EXE `,
		"msedge.exe",
		"/usr/bin/VLC.exe",
		"   ",
		"potplayermini64.exe",
	})
	want := []string{"msedge.exe", "vlc.exe", "potplayermini64.exe"}
	if len(got) != len(want) {
		t.Fatalf("expected %v, got %v", want, got)
	}
	for i := range want {
		if got[i] != want[i] {
			t.Fatalf("index %d: expected %q, got %q", i, want[i], got[i])
		}
	}
}
