package ui

import (
	"os"
	"path/filepath"
	"sync/atomic"
	"testing"
	"time"

	"dotisle/settings/prefs"
)

func TestApplyCommandReplyTriggersRefreshForAllStateUpdates(t *testing.T) {
	cases := []struct {
		name    string
		cmd     string
		key     string
		payload any
	}{
		{
			name:    "aiQuotaRefresh updates aiQuota and triggers Refresh",
			cmd:     "aiQuotaRefresh",
			key:     "aiQuota",
			payload: map[string]any{"enabled": true, "sources": []any{}},
		},
		{
			name:    "aiSessionRefresh updates aiSessions and triggers Refresh",
			cmd:     "aiSessionRefresh",
			key:     "aiSessions",
			payload: map[string]any{"enabled": true, "sessions": []any{}},
		},
		{
			name:    "calendarSyncRefresh updates calendarSync and triggers Refresh",
			cmd:     "calendarSyncRefresh",
			key:     "calendarSync",
			payload: map[string]any{"enabled": true, "events": []any{}},
		},
		{
			name:    "pluginRefresh updates plugins and triggers Refresh",
			cmd:     "pluginRefresh",
			key:     "plugins",
			payload: []any{map[string]any{"id": "demo"}},
		},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			a := newTestApp(t)
			beforeRev := a.signals().rev.Get()
			reply := map[string]any{
				"success": true,
				tc.key:    tc.payload,
			}
			shouldQuit := a.applyCommandReply(tc.cmd, reply, nil)
			if shouldQuit {
				t.Fatalf("unexpected quit=true for %s", tc.cmd)
			}
			if _, ok := a.State[tc.key]; !ok {
				t.Fatalf("expected a.State[%q] to be updated", tc.key)
			}
			afterRev := a.signals().rev.Get()
			if afterRev <= beforeRev {
				t.Fatalf("expected Refresh() to increment signal rev for %s (%s): before=%d after=%d",
					tc.cmd, tc.key, beforeRev, afterRev)
			}
		})
	}
}

func TestChooseExportBackupPathRunsAsyncAndGuardsReentry(t *testing.T) {
	a := newTestApp(t)
	a.Connected = true

	dialogStarted := make(chan struct{})
	dialogRelease := make(chan string, 1)
	asyncDone := make(chan struct{}, 1)
	var dialogCalls atomic.Int32
	var exportedPath string

	a.onApplyAsync = func(fn func()) {
		fn()
		select {
		case asyncDone <- struct{}{}:
		default:
		}
	}
	a.onCommand = func(name string, value any) {
		if name == "exportConfigBackup" {
			if m, ok := value.(map[string]any); ok {
				exportedPath, _ = m["path"].(string)
			}
		}
	}
	a.backup.saveDialogFn = func(owner uintptr, title, filter, defaultName, initialDir string) string {
		dialogCalls.Add(1)
		close(dialogStarted)
		return <-dialogRelease
	}

	// 调用 chooseExportBackupPath 必须立即返回而不阻塞主线程
	a.chooseExportBackupPath()
	if !a.backup.busy {
		t.Fatal("expected a.backup.busy == true while export file dialog is open")
	}

	select {
	case <-dialogStarted:
	case <-time.After(2 * time.Second):
		t.Fatal("timed out waiting for async export dialog goroutine to start")
	}

	// 对话框打开期间再次点击必须被 busy 守卫拦截
	a.chooseExportBackupPath()
	if got := dialogCalls.Load(); got != 1 {
		t.Fatalf("expected re-entrant chooseExportBackupPath to be ignored, dialogCalls=%d", got)
	}

	wantPath := filepath.Join(t.TempDir(), "dotisle-async-export.json")
	dialogRelease <- wantPath

	select {
	case <-asyncDone:
	case <-time.After(2 * time.Second):
		t.Fatal("timed out waiting for applyAsync completion after export dialog")
	}

	if a.backup.busy {
		t.Fatal("expected a.backup.busy == false after export dialog completes")
	}
	if exportedPath != wantPath {
		t.Fatalf("expected exportBackupToPath(%q), got %q", wantPath, exportedPath)
	}
}

func TestChooseImportBackupPathAsyncCancelAndValidFile(t *testing.T) {
	// 1. 取消选择时必须释放 busy 并刷新 UI
	t.Run("cancel resets busy and refreshes", func(t *testing.T) {
		a := newTestApp(t)
		done := make(chan struct{}, 1)
		a.onApplyAsync = func(fn func()) {
			fn()
			done <- struct{}{}
		}
		a.backup.openDialogFn = func(owner uintptr, title, filter, initialDir string) string {
			return ""
		}

		beforeRev := a.signals().rev.Get()
		a.chooseImportBackupPath()
		select {
		case <-done:
		case <-time.After(2 * time.Second):
			t.Fatal("timed out waiting for cancelled import dialog callback")
		}
		if a.backup.busy {
			t.Fatal("expected a.backup.busy == false after cancel")
		}
		if a.backup.confirmImportOpen {
			t.Fatal("expected confirmImportOpen == false after cancel")
		}
		if a.signals().rev.Get() <= beforeRev {
			t.Fatal("expected Refresh() after cancel")
		}
	})

	// 2. 选中有效备份文件后回到主线程完成校验并打开覆盖确认
	t.Run("valid file opens overwrite confirmation", func(t *testing.T) {
		a := newTestApp(t)
		srcDir := t.TempDir()
		_ = os.WriteFile(filepath.Join(srcDir, "settings.json"), []byte(`{"SettingsTheme":"Dark"}`), 0o644)
		backupFile := filepath.Join(srcDir, "dotisle-backup-async.json")
		if _, err := prefs.ExportConfigBackup(srcDir, backupFile, prefs.ExportBackupOptions{}); err != nil {
			t.Fatalf("ExportConfigBackup failed: %v", err)
		}

		done := make(chan struct{}, 1)
		a.onApplyAsync = func(fn func()) {
			fn()
			done <- struct{}{}
		}
		a.backup.openDialogFn = func(owner uintptr, title, filter, initialDir string) string {
			return backupFile
		}

		a.chooseImportBackupPath()
		select {
		case <-done:
		case <-time.After(2 * time.Second):
			t.Fatal("timed out waiting for import dialog callback")
		}
		if a.backup.busy {
			t.Fatal("expected a.backup.busy == false after import inspection")
		}
		if !a.backup.confirmImportOpen || a.backup.pendingImportPath != backupFile {
			t.Fatalf("expected confirmImportOpen=true for %q, got open=%v path=%q",
				backupFile, a.backup.confirmImportOpen, a.backup.pendingImportPath)
		}
	})
}
