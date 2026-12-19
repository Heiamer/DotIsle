package ui

import (
	"archive/zip"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"dotisle/settings/applog"
	"github.com/egoist/mygo/ui"
)

func TestHealthStatusBadgeAndBannerTransitions(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	a.Connected = true
	a.State["lastError"] = nil
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	a.Palette.ReducedMotion = true

	var commands []string
	a.onCommand = func(name string, value any) {
		commands = append(commands, name)
	}

	// 1. Healthy state: green badge, no banner.
	tt := ui.NewTester(a.View, 1080, 760)
	tt.Frame()
	if st := a.healthStatus60(); st.level != healthHealthy {
		t.Fatalf("expected healthy, got %+v", st)
	}
	if _, visible := a.healthBannerVisible60(); visible {
		t.Fatal("banner should not be visible when healthy")
	}
	if !tt.HasText("灵动岛运行中") {
		t.Fatal("missing healthy sidebar status label")
	}

	// 2. Degraded state with lastError: orange badge, banner visible, Clear invokes clearError.
	a.ApplyPacket(map[string]any{"lastError": "歌词服务超时"}, true, "")
	tt.Frame()
	if st := a.healthStatus60(); st.level != healthDegraded {
		t.Fatalf("expected degraded, got %+v", st)
	}
	if !tt.HasText("运行异常") || !tt.HasText("查看详情") || !tt.HasText("清除") {
		t.Fatal("degraded badge or health banner actions missing")
	}
	if err := tt.Click("清除"); err != nil {
		t.Fatalf("click clear: %v", err)
	}
	tt.Frame()
	if len(commands) != 1 || commands[0] != "clearError" {
		t.Fatalf("expected clearError command, got %v", commands)
	}

	// 3. Disconnected state: red badge, banner reappears, clicking sidebar status opens error drawer.
	a.ApplyPacket(nil, false, "pipe disconnected")
	tt.Frame()
	if st := a.healthStatus60(); st.level != healthDisconnected {
		t.Fatalf("expected disconnected, got %+v", st)
	}
	if !tt.HasText("灵动岛未连接") {
		t.Fatal("missing disconnected sidebar label")
	}
	if err := tt.Click("灵动岛未连接"); err != nil {
		t.Fatalf("click sidebar status: %v", err)
	}
	tt.Frame()
	if !a.errorDrawerOpen {
		t.Fatal("clicking sidebar status should open error drawer")
	}
	if !tt.HasText("运行状态与错误记录") {
		t.Fatal("error drawer title missing")
	}
}

func TestMusicPageShowsConnErrInsteadOfWaitingForPlayer(t *testing.T) {
	a := newTestApp(t)
	a.Connected = false
	a.ConnErr = "named pipe closed"
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	tok := theme60(&a.Palette)
	tt := ui.NewTester(func(c *ui.Context) { a.musicCard60(c, &tok, 0, 0, 620, 228) }, 640, 240)
	tt.Frame()
	if tt.HasText("等待播放器") {
		t.Fatal("musicCard60 should not mask ConnErr as waiting for player")
	}
	if !tt.HasText("连接异常 · named pipe closed") {
		t.Fatal("musicCard60 should display ConnErr state")
	}
}

func TestErrorHistoryBoundedAndCopyableAfterToastExpires(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Connected = true
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)

	// Fill past the 50-entry cap via ReportError and applyCommandReply.
	for i := 0; i < 60; i++ {
		a.ReportError(fmt.Sprintf("bridge error %d", i))
	}
	a.applyCommandReply("update", map[string]any{"success": false, "message": "invalid setting"}, nil)
	a.applyCommandReply("update", nil, errors.New("pipe timeout"))

	if len(a.errorHistory) != maxErrorHistory {
		t.Fatalf("expected errorHistory capped at %d, got %d", maxErrorHistory, len(a.errorHistory))
	}
	if !strings.Contains(a.errorHistory[0].Message, "连接暂时中断或超时") || !strings.Contains(a.errorHistory[0].Detail, "pipe timeout") {
		t.Fatalf("expected mapped summary and raw detail newest first, got %+v", a.errorHistory[0])
	}

	// Expire transient toast and verify drawer still keeps and copies the entry.
	a.toastAt = time.Now().Add(-5 * time.Second)
	var copied string
	origCopy := copyClipboardFn
	copyClipboardFn = func(text string) error {
		copied = text
		return nil
	}
	defer func() { copyClipboardFn = origCopy }()

	a.openErrorDrawer()
	tt := ui.NewTester(a.View, 1080, 760)
	tt.Frame()
	if a.toast != "" {
		t.Fatal("expired toast should be cleared by toastView")
	}
	if !tt.HasText("与灵动岛核心服务的连接暂时中断或超时，请确认点屿正在运行后重试。") {
		t.Fatal("error drawer should still display plain Chinese error after toast expires")
	}
	a.copyErrorEntry(a.errorHistory[0])
	if !strings.Contains(copied, "pipe timeout") {
		t.Fatalf("clipboard copy missing raw technical detail, got %q", copied)
	}
}

func TestAboutDiagnosticsAndSupportActions(t *testing.T) {
	a := newTestApp(t)
	a.Connected = true
	a.State["version"] = "5.6.2"
	a.State["bundleVersion"] = "5.6.2"
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	a.Palette.ReducedMotion = true

	// Seed a rotated desktop-host log inside a.Data/logs.
	f, err := applog.OpenSessionLog(a.Data, "desktop-host.log", applog.DefaultMaxBytes, applog.DefaultMaxBackups)
	if err != nil {
		t.Fatalf("OpenSessionLog: %v", err)
	}
	_, _ = f.WriteString("desktop host crash trace\n")
	_ = f.Close()

	var opened []string
	var revealed string
	var collectCalled bool

	origOpen := openExternalFn
	origReveal := revealExplorerFn
	openExternalFn = func(target string) error {
		opened = append(opened, target)
		return nil
	}
	revealExplorerFn = func(path string) error {
		revealed = path
		return nil
	}
	defer func() {
		openExternalFn = origOpen
		revealExplorerFn = origReveal
	}()

	a.onRequest = func(name string, value any) (map[string]any, error) {
		if name == "collectLogs" {
			collectCalled = true
			return map[string]any{
				"success": true,
				"diagnostics": map[string]any{
					"version": "5.6.2",
				},
			}, nil
		}
		return map[string]any{"success": true}, nil
	}

	tt := ui.NewTester(func(c *ui.Context) { a.aboutBody(c, &a.Palette, 20, 0, 600) }, 640, 1240)
	tt.Frame()

	for _, label := range []string{"导出诊断包", "打开数据目录", "反馈问题", "文档与常见问题"} {
		if _, ok := tt.Access(label); !ok {
			t.Fatalf("missing About support button %q", label)
		}
	}

	if err := tt.Click("导出诊断包"); err != nil {
		t.Fatalf("click export: %v", err)
	}
	tt.Frame()
	if !collectCalled {
		t.Fatal("exportDiagnosticsBundle did not invoke collectLogs")
	}
	if revealed == "" || !strings.HasSuffix(revealed, ".zip") {
		t.Fatalf("expected Explorer reveal of .zip, got %q", revealed)
	}
	if _, err := os.Stat(revealed); err != nil {
		t.Fatalf("exported zip missing on disk: %v", err)
	}
	zr, err := zip.OpenReader(revealed)
	if err != nil {
		t.Fatalf("open exported zip: %v", err)
	}
	_ = zr.Close()

	if err := tt.Click("打开数据目录"); err != nil {
		t.Fatalf("click open data folder: %v", err)
	}
	if err := tt.Click("反馈问题"); err != nil {
		t.Fatalf("click report issue: %v", err)
	}
	if err := tt.Click("文档与常见问题"); err != nil {
		t.Fatalf("click docs: %v", err)
	}
	tt.Frame()

	wantOpened := []string{filepath.Clean(a.Data), dotisleIssuesURL, dotisleDocsURL}
	if len(opened) != len(wantOpened) {
		t.Fatalf("expected %d opened targets, got %v", len(wantOpened), opened)
	}
	for i, want := range wantOpened {
		if filepath.Clean(opened[i]) != want && opened[i] != want {
			t.Fatalf("opened[%d] = %q, want %q", i, opened[i], want)
		}
	}
}
