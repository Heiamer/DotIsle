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

func TestCrashDumpArchivingRedactionAndSecurity(t *testing.T) {
	// 1. Empty / missing crashes dir never fabricates crash metadata
	emptyDataDir := t.TempDir()
	emptyBundle := BuildBundle(BundleInput{
		AppVersion: "5.6.4",
		DataDir:    emptyDataDir,
	})
	if emptyBundle.CrashDumps.Count != 0 || emptyBundle.CrashDumps.LatestCrashAt != nil || len(emptyBundle.CrashDumps.IncludedFiles) != 0 {
		t.Fatalf("empty crashes dir must not fabricate crash dumps: %+v", emptyBundle.CrashDumps)
	}

	// 2. Real crashes/ directory with .dmp, paired summary containing secrets, oversized .dmp, and invalid/traversal filenames
	dataDir := t.TempDir()
	crashDir := filepath.Join(dataDir, "crashes")
	if err := os.MkdirAll(crashDir, 0o755); err != nil {
		t.Fatal(err)
	}

	oldDmp := filepath.Join(crashDir, "dotisle-crash-20261225-090000-pid100.dmp")
	newDmp := filepath.Join(crashDir, "dotisle-crash-20261226-101500-pid200.dmp")
	newSummary := filepath.Join(crashDir, "dotisle-crash-20261226-101500-pid200.json")
	unsafeFile := filepath.Join(crashDir, "ignored.exe")

	if err := os.WriteFile(oldDmp, []byte("MDMP-OLD-PAYLOAD"), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(newDmp, []byte("MDMP-NEW-REAL-PAYLOAD-12345"), 0o600); err != nil {
		t.Fatal(err)
	}
	summaryPayload := `{
		"schemaVersion": 1,
		"exceptionCode": "0xC0000005",
		"exceptionName": "EXCEPTION_ACCESS_VIOLATION",
		"note": "Bearer sk-superSecretCrashKey123456 at C:\\Users\\BobSecret\\DotIsle",
		"token": "raw-crash-secret-token"
	}`
	if err := os.WriteFile(newSummary, []byte(summaryPayload), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(unsafeFile, []byte("should-not-be-packed"), 0o600); err != nil {
		t.Fatal(err)
	}

	oldTime := time.Date(2026, 12, 25, 9, 0, 0, 0, time.UTC)
	newTime := time.Date(2026, 12, 26, 10, 15, 0, 0, time.UTC)
	_ = os.Chtimes(oldDmp, oldTime, oldTime)
	_ = os.Chtimes(newDmp, newTime, newTime)
	_ = os.Chtimes(newSummary, newTime, newTime)

	// Path traversal filename validator checks
	for _, bad := range []string{"../escape.dmp", `..\escape.dmp`, "sub/a.dmp", ".hidden.dmp", "evil.exe", ""} {
		if IsSafeCrashFileName(bad) {
			t.Fatalf("expected IsSafeCrashFileName to reject %q", bad)
		}
	}

	// Symlink inside crashes/ must be ignored
	secretOutside := filepath.Join(dataDir, "outside-secret.dmp")
	if err := os.WriteFile(secretOutside, []byte("OUTSIDE-SECRET"), 0o600); err != nil {
		t.Fatal(err)
	}
	_ = os.Symlink(secretOutside, filepath.Join(crashDir, "dotisle-crash-20261226-120000-pid999.dmp"))

	// 2a. Default mode (IncludeRawCrashDumps == false): NEVER packs raw .dmp files,
	// packs ONLY redacted .json summary, and honestly keeps Redacted == true.
	defaultBundle := BuildBundle(BundleInput{
		AppVersion: "5.6.4",
		DataDir:    dataDir,
	})
	if !defaultBundle.Redacted {
		t.Fatalf("default bundle without raw .dmp must have Redacted=true")
	}
	if defaultBundle.CrashDumps.RawDumpsIncluded || defaultBundle.CrashDumps.ContainsUnredactedDumps {
		t.Fatalf("default bundle must not mark raw dumps included: %+v", defaultBundle.CrashDumps)
	}
	if defaultBundle.CrashDumps.Count != 2 {
		t.Fatalf("expected 2 real crash dumps inventoried (symlink ignored), got %d (%+v)", defaultBundle.CrashDumps.Count, defaultBundle.CrashDumps)
	}
	if defaultBundle.CrashDumps.LatestCrashAt == nil || !defaultBundle.CrashDumps.LatestCrashAt.Equal(newTime) {
		t.Fatalf("expected LatestCrashAt=%v, got %v", newTime, defaultBundle.CrashDumps.LatestCrashAt)
	}
	if len(defaultBundle.CrashDumps.SkippedFiles) != 2 || defaultBundle.CrashDumps.SkippedFiles[0].SkippedReason != "raw_dump_excluded_by_default" {
		t.Fatalf("expected both raw .dmp files recorded as raw_dump_excluded_by_default, got %+v", defaultBundle.CrashDumps.SkippedFiles)
	}

	readZipMembers := func(b DiagnosticBundle) map[string][]byte {
		t.Helper()
		rawZIP, err := ExportZIP(b)
		if err != nil {
			t.Fatalf("ExportZIP failed: %v", err)
		}
		zr, err := zip.NewReader(bytes.NewReader(rawZIP), int64(len(rawZIP)))
		if err != nil {
			t.Fatalf("invalid zip: %v", err)
		}
		out := map[string][]byte{}
		for _, f := range zr.File {
			rc, err := f.Open()
			if err != nil {
				t.Fatal(err)
			}
			data, err := io.ReadAll(rc)
			_ = rc.Close()
			if err != nil {
				t.Fatal(err)
			}
			out[f.Name] = data
		}
		return out
	}

	wantNewDmp := "crashes/dotisle-crash-20261226-101500-pid200.dmp"
	wantOldDmp := "crashes/dotisle-crash-20261225-090000-pid100.dmp"
	wantNewSummary := "crashes/dotisle-crash-20261226-101500-pid200.json"

	defaultMembers := readZipMembers(defaultBundle)
	if _, leaked := defaultMembers[wantNewDmp]; leaked {
		t.Fatal("default diagnostic ZIP must NEVER pack raw .dmp memory dump")
	}
	if _, leaked := defaultMembers[wantOldDmp]; leaked {
		t.Fatal("default diagnostic ZIP must NEVER pack older raw .dmp memory dump")
	}
	defaultSummaryInZip := string(defaultMembers[wantNewSummary])
	if !strings.Contains(defaultSummaryInZip, "EXCEPTION_ACCESS_VIOLATION") {
		t.Fatalf("default ZIP missing redacted exception summary: %s", defaultSummaryInZip)
	}
	for _, secret := range []string{"sk-superSecretCrashKey123456", "BobSecret", "raw-crash-secret-token"} {
		if strings.Contains(defaultSummaryInZip, secret) {
			t.Fatalf("default crash summary in zip leaked secret %q:\n%s", secret, defaultSummaryInZip)
		}
	}
	var defaultManifest map[string]any
	if err := json.Unmarshal(defaultMembers["manifest.json"], &defaultManifest); err != nil {
		t.Fatalf("default manifest.json invalid: %v", err)
	}
	if defaultManifest["redacted"] != true {
		t.Fatalf("default manifest.json must report redacted=true, got %v", defaultManifest["redacted"])
	}

	// 2b. Explicit opt-in mode (IncludeRawCrashDumps == true): packs .dmp and MUST mark Redacted == false.
	optInBundle := BuildBundle(BundleInput{
		AppVersion:           "5.6.4",
		DataDir:              dataDir,
		IncludeRawCrashDumps: true,
	})
	if optInBundle.Redacted {
		t.Fatalf("opt-in bundle containing raw .dmp memory dumps MUST have Redacted=false")
	}
	if !optInBundle.CrashDumps.RawDumpsIncluded || !optInBundle.CrashDumps.ContainsUnredactedDumps {
		t.Fatalf("opt-in bundle must mark RawDumpsIncluded and ContainsUnredactedDumps true: %+v", optInBundle.CrashDumps)
	}

	members := readZipMembers(optInBundle)
	if got := string(members[wantNewDmp]); got != "MDMP-NEW-REAL-PAYLOAD-12345" {
		t.Fatalf("missing or mismatched minidump member %s: %q", wantNewDmp, got)
	}
	summaryInZip := string(members[wantNewSummary])
	if !strings.Contains(summaryInZip, "EXCEPTION_ACCESS_VIOLATION") {
		t.Fatalf("missing exception summary in zip: %s", summaryInZip)
	}
	for _, secret := range []string{"sk-superSecretCrashKey123456", "BobSecret", "raw-crash-secret-token"} {
		if strings.Contains(summaryInZip, secret) {
			t.Fatalf("crash summary in zip leaked secret %q:\n%s", secret, summaryInZip)
		}
	}
	if _, leaked := members["crashes/dotisle-crash-20261226-120000-pid999.dmp"]; leaked {
		t.Fatal("symlink crash dump must not be packed into ZIP")
	}
	if _, leaked := members["crashes/ignored.exe"]; leaked {
		t.Fatal("non-dump file must not be packed into ZIP")
	}
	if !strings.Contains(string(members["manifest.json"]), wantNewDmp) {
		t.Fatalf("manifest.json must list included crash dump %s", wantNewDmp)
	}
	var optInManifest map[string]any
	if err := json.Unmarshal(members["manifest.json"], &optInManifest); err != nil {
		t.Fatalf("opt-in manifest.json invalid: %v", err)
	}
	if optInManifest["redacted"] != false {
		t.Fatalf("opt-in manifest.json containing raw .dmp MUST report redacted=false, got %v", optInManifest["redacted"])
	}

	// 3. Oversized single .dmp (>16 MiB) is skipped cleanly with honest metadata when opt-in is enabled
	bigDir := t.TempDir()
	bigCrashDir := filepath.Join(bigDir, "crashes")
	if err := os.MkdirAll(bigCrashDir, 0o755); err != nil {
		t.Fatal(err)
	}
	hugeDmp := filepath.Join(bigCrashDir, "dotisle-crash-20261226-110000-pid300.dmp")
	f, err := os.Create(hugeDmp)
	if err != nil {
		t.Fatal(err)
	}
	if err := f.Truncate(MaxCrashDumpIncludeBytes + 4096); err != nil {
		_ = f.Close()
		t.Fatal(err)
	}
	_ = f.Close()

	bigBundle := BuildBundle(BundleInput{
		AppVersion:           "5.6.4",
		DataDir:              bigDir,
		IncludeRawCrashDumps: true,
	})
	if bigBundle.CrashDumps.Count != 1 || len(bigBundle.CrashDumps.SkippedFiles) != 1 ||
		bigBundle.CrashDumps.SkippedFiles[0].SkippedReason != "exceeds_single_file_limit" {
		t.Fatalf("expected oversized minidump to be skipped honestly, got %+v", bigBundle.CrashDumps)
	}
	if !bigBundle.Redacted {
		t.Fatalf("when oversized raw .dmp was skipped and zero .dmp packed, bundle stays Redacted=true")
	}

	// 4. Total 24 MiB crash payload quota boundary (opt-in): two 13 MiB dumps (each <= 16 MiB, combined 26 MiB > 24 MiB)
	quotaDir := t.TempDir()
	quotaCrashDir := filepath.Join(quotaDir, "crashes")
	if err := os.MkdirAll(quotaCrashDir, 0o755); err != nil {
		t.Fatal(err)
	}
	const thirteenMiB int64 = 13 * 1024 * 1024
	for i, name := range []string{
		"dotisle-crash-20261226-100001-pid401.dmp",
		"dotisle-crash-20261226-100002-pid402.dmp",
	} {
		p := filepath.Join(quotaCrashDir, name)
		df, createErr := os.Create(p)
		if createErr != nil {
			t.Fatal(createErr)
		}
		if err := df.Truncate(thirteenMiB); err != nil {
			_ = df.Close()
			t.Fatal(err)
		}
		_ = df.Close()
		mt := time.Date(2026, 12, 26, 10, 0, i+1, 0, time.UTC)
		_ = os.Chtimes(p, mt, mt)
	}
	quotaSummary, quotaPayloads := CollectCrashArtifactsWithOptions(quotaCrashDir, CrashCollectOptions{IncludeRawDumps: true})
	if quotaSummary.Count != 2 {
		t.Fatalf("expected 2 dumps counted, got %d", quotaSummary.Count)
	}
	if len(quotaPayloads) != 1 {
		t.Fatalf("expected exactly 1 dump packed within 24 MiB quota, got %d", len(quotaPayloads))
	}
	var totalPacked int64
	for _, p := range quotaPayloads {
		totalPacked += int64(len(p.Data))
	}
	if totalPacked > MaxTotalCrashPayloadBytes {
		t.Fatalf("packed crash bytes %d exceeded 24 MiB quota %d", totalPacked, MaxTotalCrashPayloadBytes)
	}
	if len(quotaSummary.SkippedFiles) != 1 || quotaSummary.SkippedFiles[0].SkippedReason != "exceeds_bundle_crash_quota" {
		t.Fatalf("expected second 13 MiB dump skipped for exceeds_bundle_crash_quota, got %+v", quotaSummary.SkippedFiles)
	}

	// 5. Symlinked crashes directory itself must be rejected (both default and opt-in)
	symRootDir := t.TempDir()
	symTargetDir := filepath.Join(symRootDir, "real-crashes")
	if err := os.MkdirAll(symTargetDir, 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(symTargetDir, "dotisle-crash-20261226-100003-pid501.dmp"), []byte("MDMP-SYM"), 0o600); err != nil {
		t.Fatal(err)
	}
	symLinkDir := filepath.Join(symRootDir, "crashes-link")
	if err := os.Symlink(symTargetDir, symLinkDir); err == nil {
		symSummary, symPayloads := CollectCrashArtifactsWithOptions(symLinkDir, CrashCollectOptions{IncludeRawDumps: true})
		if symSummary.Count != 0 || len(symPayloads) != 0 {
			t.Fatalf("symlinked crashes directory must be rejected, got summary=%+v payloads=%d", symSummary, len(symPayloads))
		}
	}
}
