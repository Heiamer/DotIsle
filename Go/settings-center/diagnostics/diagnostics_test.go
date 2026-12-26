package diagnostics

import (
	"archive/zip"
	"bytes"
	"encoding/json"
	"errors"
	"io"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"
)

func TestConnErrorClassificationAndRecovery(t *testing.T) {
	now := time.Date(2026, 12, 25, 10, 0, 0, 0, time.UTC)

	cases := []struct {
		name      string
		err       error
		wantCode  string
		retryable bool
	}{
		{"timeout", os.ErrDeadlineExceeded, "PIPE_TIMEOUT", true},
		{"not_found", errors.New("灵动岛未连接，请先启动主程序。"), "PIPE_NOT_FOUND", true},
		{"busy", errors.New("All pipe instances are busy"), "PIPE_BUSY", true},
		{"denied", os.ErrPermission, "PIPE_ACCESS_DENIED", false},
		{"mismatch", errors.New("控制中心与当前点屿实例不匹配。"), "INSTANCE_MISMATCH", false},
		{"eof", io.EOF, "PIPE_EOF", true},
		{"decode", errors.New("invalid character 'x' looking for beginning of value"), "PROTOCOL_DECODE_ERROR", false},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			info := ClassifyConnError(tc.err, "state", "pipe=test", now)
			if info.Code != tc.wantCode {
				t.Fatalf("got code %q want %q", info.Code, tc.wantCode)
			}
			if info.Retryable != tc.retryable {
				t.Fatalf("got retryable %v want %v", info.Retryable, tc.retryable)
			}
			if info.Command != "state" || !info.Timestamp.Equal(now) {
				t.Fatalf("unexpected metadata: %+v", info)
			}
		})
	}

	tracker := NewConnStatusTracker()
	tracker.RecordConnected(now)
	f1 := tracker.RecordFailure(ClassifyConnError(io.EOF, "state", "retry-1", now.Add(time.Second)))
	f2 := tracker.RecordFailure(ClassifyConnError(os.ErrDeadlineExceeded, "state", "retry-2", now.Add(2*time.Second)))
	if f1.ConsecutiveFails != 1 || f2.ConsecutiveFails != 2 {
		t.Fatalf("consecutive fail counts wrong: %d, %d", f1.ConsecutiveFails, f2.ConsecutiveFails)
	}
	snap := tracker.Snapshot()
	if snap.Connected || snap.DisconnectCount != 1 || snap.CurrentError == nil || snap.CurrentError.Code != "PIPE_TIMEOUT" {
		t.Fatalf("unexpected disconnected snapshot: %+v", snap)
	}

	// Recover connection: CurrentError clears, but LastError is retained for post-mortem diagnostics.
	tracker.RecordConnected(now.Add(5 * time.Second))
	rec := tracker.Snapshot()
	if !rec.Connected || rec.CurrentError != nil || rec.ReconnectCount != 1 || rec.ConsecutiveFails != 0 {
		t.Fatalf("unexpected recovered snapshot: %+v", rec)
	}
	if rec.LastError == nil || rec.LastError.Code != "PIPE_TIMEOUT" {
		t.Fatalf("expected LastError retained after recovery, got %+v", rec.LastError)
	}
}

func TestErrorRingOverflowAndConcurrency(t *testing.T) {
	ring := NewErrorRingBuffer(5)
	for i := 1; i <= 12; i++ {
		ring.Push(CategoryIPC, "ERR", "Bearer secret_tok_12345", "ctx", "test", time.Now())
	}
	snap := ring.Snapshot()
	if snap.Capacity != 5 || snap.TotalRecorded != 12 || snap.RetainedCount != 5 || snap.DroppedCount != 7 {
		t.Fatalf("unexpected ring snapshot stats: %+v", snap)
	}
	if snap.Entries[0].Seq != 8 || snap.Entries[4].Seq != 12 {
		t.Fatalf("expected FIFO retention seq 8..12, got %d..%d", snap.Entries[0].Seq, snap.Entries[4].Seq)
	}
	if strings.Contains(snap.Entries[0].Message, "secret_tok_12345") {
		t.Fatalf("error ring failed to redact secret: %q", snap.Entries[0].Message)
	}

	mt := NewErrorRingBuffer(32)
	var wg sync.WaitGroup
	for g := 0; g < 4; g++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			for i := 0; i < 100; i++ {
				mt.Push(CategoryWidget, "WIDGET_ERR", "failed", "loop", "worker", time.Now())
			}
		}()
	}
	wg.Wait()
	mtSnap := mt.Snapshot()
	if mtSnap.TotalRecorded != 400 || mtSnap.RetainedCount != 32 || mtSnap.DroppedCount != 368 {
		t.Fatalf("concurrent ring stats mismatch: %+v", mtSnap)
	}
}

func TestRedactionAndBundleExportJSONAndZIP(t *testing.T) {
	dir := t.TempDir()
	logPath := filepath.Join(dir, "runtime.log")
	logContent := "2026-12-25 INFO started\n2026-12-25 ERR auth Bearer eyJsecretToken999 for alice@example.com at C:\\Users\\AliceSecret\\DotIsle\n"
	if err := os.WriteFile(logPath, []byte(logContent), 0o600); err != nil {
		t.Fatal(err)
	}

	tracker := NewConnStatusTracker()
	tracker.RecordFailure(ClassifyConnError(errors.New("pipe failed token=ghp_1234567890abcdefghij"), "state", "C:\\Users\\AliceSecret\\pipe", time.Now()))

	ring := NewErrorRingBuffer(16)
	ring.Push(CategoryPrefs, "PREFS_CORRUPT", "invalid json password=mySecretPass", "C:\\Users\\AliceSecret\\preferences.json", "prefs", time.Now())

	bundle := BuildBundle(BundleInput{
		AppVersion: "5.6.4",
		DataDir:    `C:\Users\AliceSecret\AppData\Roaming\DotIsle`,
		ConnStatus: tracker.Snapshot(),
		PrefsStatus: PrefsDiagStatus{
			ReadOnly:   true,
			Corrupt:    true,
			LoadError:  "corrupt file at C:\\Users\\AliceSecret\\preferences.json",
			BackupPath: "C:\\Users\\AliceSecret\\preferences.json.corrupt.20261225-100000.000.bak",
		},
		ConfigSnapshot: map[string]any{
			"TaskbarModeEnabled": true,
			"ImapPassword":       "ultra-secret-imap-pw",
			"Nested": map[string]any{
				"apiToken": "sk-1234567890abcdefghijkl",
				"city":     "Shanghai",
			},
		},
		PrefsSnapshot: map[string]any{
			"dark": true,
		},
		ErrorRing: ring.Snapshot(),
		LogFiles:  []string{logPath},
	})

	rawJSON, err := ExportJSON(bundle)
	if err != nil {
		t.Fatal(err)
	}
	jsonStr := string(rawJSON)
	for _, secret := range []string{
		"eyJsecretToken999",
		"alice@example.com",
		"AliceSecret",
		"ghp_1234567890abcdefghij",
		"mySecretPass",
		"ultra-secret-imap-pw",
		"sk-1234567890abcdefghijkl",
	} {
		if strings.Contains(jsonStr, secret) {
			t.Fatalf("sensitive string %q leaked in exported JSON:\n%s", secret, jsonStr)
		}
	}
	if !strings.Contains(jsonStr, `"TaskbarModeEnabled": true`) || !strings.Contains(jsonStr, `"city": "Shanghai"`) {
		t.Fatalf("non-sensitive config fields missing from JSON")
	}

	jsonQuoted := RedactText(`{"password":"json-secret-pw","token": "json-token-val","apiKey": "json-api-key","authorization": "Bearer json-auth"}`, 1024)
	for _, secret := range []string{"json-secret-pw", "json-token-val", "json-api-key", "json-auth"} {
		if strings.Contains(jsonQuoted, secret) {
			t.Fatalf("JSON quoted secret %q leaked after redaction: %s", secret, jsonQuoted)
		}
	}
	if !strings.Contains(jsonQuoted, "[REDACTED]") {
		t.Fatalf("JSON quoted keys must emit redacted marker, got %s", jsonQuoted)
	}

	rawZIP, err := ExportZIP(bundle)
	if err != nil {
		t.Fatal(err)
	}
	zr, err := zip.NewReader(bytes.NewReader(rawZIP), int64(len(rawZIP)))
	if err != nil {
		t.Fatalf("invalid zip archive: %v", err)
	}
	seenFiles := map[string]string{}
	for _, f := range zr.File {
		rc, err := f.Open()
		if err != nil {
			t.Fatal(err)
		}
		b, err := io.ReadAll(rc)
		_ = rc.Close()
		if err != nil {
			t.Fatal(err)
		}
		seenFiles[f.Name] = string(b)
		if strings.Contains(string(b), "AliceSecret") || strings.Contains(string(b), "ultra-secret-imap-pw") {
			t.Fatalf("secret leaked in zip member %s", f.Name)
		}
	}
	for _, want := range []string{"manifest.json", "diagnostics.json", "errors.json", "config-redacted.json", "logs-summary.txt"} {
		if _, ok := seenFiles[want]; !ok {
			t.Fatalf("missing expected zip member %q", want)
		}
	}
	var parsed map[string]any
	if err := json.Unmarshal([]byte(seenFiles["diagnostics.json"]), &parsed); err != nil {
		t.Fatalf("diagnostics.json inside zip is not valid JSON: %v", err)
	}

	outPath, err := WriteBundleToFile(dir, "zip", bundle)
	if err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(outPath); err != nil {
		t.Fatalf("written bundle file missing: %v", err)
	}
}

func TestExtendedRedactionPatterns(t *testing.T) {
	sample := strings.Join([]string{
		"caldav=https://alice:SuperPass123!@cal.example.com/dav?token=tok_abc987&sig=deadbeef99",
		"jwt=eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.eyJzdWIiOiIxMjM0NTY3ODkwIn0.SflKxwRJSMeKKF2QT4fwpMeJf36POk6yJV_adQssw5c",
		"path=/home/alice_dev/secrets/config.json",
		"-----BEGIN RSA PRIVATE KEY-----\nMIIEpAIBAAKCAQEAsecretBody12345\n-----END RSA PRIVATE KEY-----",
	}, "\n")

	redacted := RedactText(sample, 4096)
	for _, secret := range []string{
		"SuperPass123!",
		"tok_abc987",
		"deadbeef99",
		"SflKxwRJSMeKKF2QT4fwpMeJf36POk6yJV_adQssw5c",
		"alice_dev",
		"MIIEpAIBAAKCAQEAsecretBody12345",
	} {
		if strings.Contains(redacted, secret) {
			t.Fatalf("extended secret %q leaked after redaction:\n%s", secret, redacted)
		}
	}
	for _, marker := range []string{"[REDACTED_PRIVATE_KEY]", "[REDACTED_JWT]", "https://[REDACTED]:[REDACTED]@cal.example.com/dav?token=[REDACTED]&sig=[REDACTED]", "/home/[REDACTED]/secrets/config.json"} {
		if !strings.Contains(redacted, marker) {
			t.Fatalf("expected redaction marker %q in:\n%s", marker, redacted)
		}
	}
	if !IsSensitiveKey("caldavPass") || !IsSensitiveKey("client_secret") || !IsSensitiveKey("passphrase") {
		t.Fatal("expected new sensitive key names to be detected")
	}
}
