package diagnostics

import (
	"archive/zip"
	"encoding/json"
	"errors"
	"io"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"dotisle/settings/applog"
)

func readZipEntries(t *testing.T, zipPath string) map[string]string {
	t.Helper()
	r, err := zip.OpenReader(zipPath)
	if err != nil {
		t.Fatalf("open zip %s: %v", zipPath, err)
	}
	defer r.Close()
	entries := make(map[string]string, len(r.File))
	for _, f := range r.File {
		rc, err := f.Open()
		if err != nil {
			t.Fatalf("open entry %s: %v", f.Name, err)
		}
		b, err := io.ReadAll(rc)
		_ = rc.Close()
		if err != nil {
			t.Fatalf("read entry %s: %v", f.Name, err)
		}
		entries[f.Name] = string(b)
	}
	return entries
}

func TestExportBundleIncludesLogsPanicAndRedactsSecrets(t *testing.T) {
	dataDir := t.TempDir()
	tempDir := t.TempDir()

	// Create rotated desktop-host logs
	for _, msg := range []string{"crash-1 Authorization: Bearer supersecret123456\n", "crash-2 token=my-quota-secret\n"} {
		f, err := applog.OpenSessionLog(dataDir, "desktop-host.log", applog.DefaultMaxBytes, applog.DefaultMaxBackups)
		if err != nil {
			t.Fatalf("OpenSessionLog: %v", err)
		}
		_, _ = f.WriteString(msg)
		_ = f.Close()
	}

	// Create settings-center.log
	rw, err := applog.NewRotatingWriter(filepath.Join(applog.LogsDir(dataDir), "settings-center.log"), applog.DefaultMaxBytes, applog.DefaultMaxBackups)
	if err != nil {
		t.Fatalf("NewRotatingWriter: %v", err)
	}
	_, _ = rw.Write([]byte("local API: bind failed password=imap_secret_pw\n"))
	_ = rw.Close()

	// Create %TEMP%\view-panic.txt
	if err := os.WriteFile(filepath.Join(tempDir, "view-panic.txt"), []byte("view panic: sk-secretkey1234567890\n"), 0o600); err != nil {
		t.Fatalf("write view-panic.txt: %v", err)
	}

	fixedTime := time.Date(2026, 12, 18, 20, 15, 30, 0, time.UTC)
	zipPath, err := ExportBundle(BundleInput{
		DataDir:    dataDir,
		TempDir:    tempDir,
		AppVersion: "5.6.2",
		Connected:  true,
		CollectLogsReply: map[string]any{
			"success": true,
			"diagnostics": map[string]any{
				"version":             "5.6.2",
				"processId":           float64(4242),
				"taskbarMode":         false,
				"lastError":           "pipe timeout",
				"mailAccounts":        []any{map[string]any{"user": "a@b.com", "password": "raw-mail-password"}},
				"aiQuota":             map[string]any{"token": "raw-ai-token"},
				"notificationHistory": []any{map[string]any{"body": "private chat message body"}},
			},
		},
		DrawerErrors: []ErrorEntry{
			{ID: 1, Timestamp: fixedTime, Source: "指令 update", Message: "failed with Bearer abcdef123456789"},
		},
		Now: fixedTime,
	})
	if err != nil {
		t.Fatalf("ExportBundle: %v", err)
	}
	if !strings.HasSuffix(zipPath, "dotisle-diagnostics-20261218-201530.zip") {
		t.Fatalf("unexpected zip filename: %s", zipPath)
	}

	entries := readZipEntries(t, zipPath)
	for _, want := range []string{
		"dotisle-diagnostics.json",
		"logs/desktop-host.log",
		"logs/desktop-host.log.1",
		"logs/settings-center.log",
		"view-panic.txt",
		"drawer-errors.json",
	} {
		if _, ok := entries[want]; !ok {
			t.Fatalf("missing expected zip entry %q; got keys: %v", want, entries)
		}
	}

	// Ensure all sensitive values were stripped or redacted across the entire archive.
	forbidden := []string{
		"raw-mail-password",
		"raw-ai-token",
		"private chat message body",
		"supersecret123456",
		"my-quota-secret",
		"imap_secret_pw",
		"sk-secretkey1234567890",
		"abcdef123456789",
	}
	for name, content := range entries {
		for _, secret := range forbidden {
			if strings.Contains(content, secret) {
				t.Fatalf("zip entry %s leaked secret %q: %s", name, secret, content)
			}
		}
	}

	var snap map[string]any
	if err := json.Unmarshal([]byte(entries["dotisle-diagnostics.json"]), &snap); err != nil {
		t.Fatalf("unmarshal snapshot: %v", err)
	}
	if snap["version"] != "5.6.2" {
		t.Fatalf("expected version 5.6.2, got %v", snap["version"])
	}
	for _, strippedKey := range []string{"mailAccounts", "aiQuota", "notificationHistory"} {
		if _, exists := snap[strippedKey]; exists {
			t.Fatalf("expected key %q to be stripped from diagnostics snapshot", strippedKey)
		}
	}
}

func TestExportBundleWorksWhenIslandCoreDisconnected(t *testing.T) {
	dataDir := t.TempDir()
	zipPath, err := ExportBundle(BundleInput{
		DataDir:        dataDir,
		TempDir:        t.TempDir(),
		AppVersion:     "5.6.2",
		Connected:      false,
		ConnErr:        "pipe unavailable",
		CollectLogsErr: errors.New("not connected"),
		Now:            time.Date(2026, 12, 18, 21, 0, 0, 0, time.UTC),
	})
	if err != nil {
		t.Fatalf("ExportBundle disconnected: %v", err)
	}
	entries := readZipEntries(t, zipPath)
	var snap map[string]any
	if err := json.Unmarshal([]byte(entries["dotisle-diagnostics.json"]), &snap); err != nil {
		t.Fatalf("unmarshal fallback snapshot: %v", err)
	}
	if snap["version"] != "5.6.2" || snap["connected"] != false || snap["connErr"] != "pipe unavailable" {
		t.Fatalf("unexpected fallback snapshot: %+v", snap)
	}
}
