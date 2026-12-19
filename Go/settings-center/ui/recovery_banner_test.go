package ui

import (
	"os"
	"path/filepath"
	"testing"

	"dotisle/settings/applog"
	"github.com/egoist/mygo/ui"
)

func TestRecoveryBannerForDesktopHostCircuitBreaker(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	a.Connected = true
	a.State["lastError"] = nil
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	a.Palette.ReducedMotion = true

	logDir := applog.LogsDir(a.Data)
	if err := os.MkdirAll(logDir, 0o700); err != nil {
		t.Fatalf("mkdir logs: %v", err)
	}
	logPath := filepath.Join(logDir, "desktop-host.log")
	if err := os.WriteFile(logPath, []byte("Exception 0xc0000005\n"), 0o600); err != nil {
		t.Fatalf("write desktop-host.log: %v", err)
	}

	var retried bool
	a.OnRetryDesktopHost = func() {
		retried = true
	}

	var opened []string
	origOpen := openExternalFn
	openExternalFn = func(target string) error {
		opened = append(opened, target)
		return nil
	}
	defer func() { openExternalFn = origOpen }()

	a.SetDesktopHostHealth(HostHealth{
		Tripped:             true,
		ConsecutiveFailures: 5,
		LastError:           "桌面组件宿主连续崩溃已暂停重启",
		LogPath:             logPath,
	})

	tt := ui.NewTester(a.View, 1080, 760)
	tt.Frame()

	st, visible := a.healthBannerVisible60()
	if !visible || !st.canRetry || st.level != healthDegraded {
		t.Fatalf("expected persistent degraded recovery banner, got visible=%v st=%+v", visible, st)
	}
	if !tt.HasText("桌面组件宿主已暂停") || !tt.HasText("重试") || !tt.HasText("打开日志") {
		t.Fatal("expected desktop host recovery banner title and Retry / Open Log buttons")
	}

	if err := tt.Click("打开日志"); err != nil {
		t.Fatalf("click open log: %v", err)
	}
	if len(opened) != 1 || filepath.Clean(opened[0]) != filepath.Clean(logPath) {
		t.Fatalf("expected desktop-host.log opened, got %v", opened)
	}

	if err := tt.Click("重试"); err != nil {
		t.Fatalf("click retry: %v", err)
	}
	tt.Frame()
	if !retried {
		t.Fatal("clicking Retry must invoke OnRetryDesktopHost")
	}
	if _, stillVisible := a.healthBannerVisible60(); stillVisible {
		t.Fatal("banner should clear once desktop host health resets")
	}
}

func TestRecoveryBannerForRenderHostCircuitBreaker(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	a.Connected = true
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	a.Palette.ReducedMotion = true

	logDir := applog.LogsDir(a.Data)
	if err := os.MkdirAll(logDir, 0o700); err != nil {
		t.Fatalf("mkdir logs: %v", err)
	}
	renderLogPath := filepath.Join(logDir, "island-render.log")
	if err := os.WriteFile(renderLogPath, []byte("[2026-12-18 12:00:00] render HRESULT 0x887A0005 failed\n"), 0o600); err != nil {
		t.Fatalf("write island-render.log: %v", err)
	}

	var commands []string
	a.onCommand = func(name string, value any) {
		commands = append(commands, name)
	}

	var opened []string
	origOpen := openExternalFn
	openExternalFn = func(target string) error {
		opened = append(opened, target)
		return nil
	}
	defer func() { openExternalFn = origOpen }()

	a.ApplyPacket(map[string]any{
		"renderHealth": map[string]any{
			"tripped":   true,
			"failures":  float64(6),
			"lastError": "HRESULT 0x887A0005",
			"logPath":   renderLogPath,
		},
	}, true, "")

	tt := ui.NewTester(a.View, 1080, 760)
	tt.Frame()

	st, visible := a.healthBannerVisible60()
	if !visible || !st.canRetry || st.level != healthDegraded {
		t.Fatalf("expected persistent render recovery banner, got visible=%v st=%+v", visible, st)
	}
	if !tt.HasText("灵动岛渲染已暂停") || !tt.HasText("重试") || !tt.HasText("打开日志") {
		t.Fatal("expected render recovery banner title and Retry / Open Log buttons")
	}

	if err := tt.Click("打开日志"); err != nil {
		t.Fatalf("click open log: %v", err)
	}
	if len(opened) != 1 || filepath.Clean(opened[0]) != filepath.Clean(renderLogPath) {
		t.Fatalf("expected island-render.log opened, got %v", opened)
	}

	if err := tt.Click("重试"); err != nil {
		t.Fatalf("click retry: %v", err)
	}
	if len(commands) != 1 || commands[0] != "renderRetry" {
		t.Fatalf("expected renderRetry command, got %v", commands)
	}
}
