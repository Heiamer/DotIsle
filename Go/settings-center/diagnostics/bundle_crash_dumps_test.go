package diagnostics

import (
	"archive/zip"
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
	"testing"
	"time"
)

func TestCollectCrashDumpMetadataAndOfflineBundle(t *testing.T) {
	dir := t.TempDir()
	crashDir := filepath.Join(dir, "CrashDumps")
	if err := os.MkdirAll(crashDir, 0o755); err != nil {
		t.Fatalf("mkdir CrashDumps: %v", err)
	}

	older := filepath.Join(crashDir, "dotisle-crash-20260401T000001Z-pid100-0xC0000005.dmp")
	newer := filepath.Join(crashDir, "dotisle-crash-20260401T000002Z-pid101-0xC0000005.dmp")
	ignored := filepath.Join(crashDir, "notes.txt")
	if err := os.WriteFile(older, []byte("MDMP-older"), 0o600); err != nil {
		t.Fatalf("write older dump: %v", err)
	}
	if err := os.WriteFile(newer, []byte("MDMP-newer-12345"), 0o600); err != nil {
		t.Fatalf("write newer dump: %v", err)
	}
	if err := os.WriteFile(ignored, []byte("ignore me"), 0o600); err != nil {
		t.Fatalf("write ignored file: %v", err)
	}
	t1 := time.Date(2026, 4, 1, 0, 0, 1, 0, time.UTC)
	t2 := time.Date(2026, 4, 1, 0, 0, 2, 0, time.UTC)
	_ = os.Chtimes(older, t1, t1)
	_ = os.Chtimes(newer, t2, t2)

	dumps := CollectCrashDumpMetadata(dir, 10)
	if len(dumps) != 2 {
		t.Fatalf("expected 2 .dmp files, got %d", len(dumps))
	}
	if dumps[0].Name != filepath.Base(newer) || dumps[1].Name != filepath.Base(older) {
		t.Fatalf("expected newest-first order, got %+v", dumps)
	}
	if dumps[0].SizeBytes != int64(len("MDMP-newer-12345")) {
		t.Fatalf("unexpected sizeBytes: %d", dumps[0].SizeBytes)
	}

	bundle := BuildBundle(BundleInput{
		AppVersion: "6.0.0",
		DataDir:    dir,
		Offline:    true,
	})
	if !bundle.Offline {
		t.Fatalf("expected Offline=true in diagnostic bundle")
	}
	if len(bundle.CrashDumps) != 2 {
		t.Fatalf("expected 2 crash dumps attached to bundle, got %d", len(bundle.CrashDumps))
	}
	outPath, err := WriteBundleToFile(filepath.Join(dir, "Diagnostics"), "zip", bundle)
	if err != nil {
		t.Fatalf("WriteBundleToFile failed: %v", err)
	}
	if !strings.HasSuffix(outPath, ".zip") {
		t.Fatalf("expected .zip output path, got %q", outPath)
	}
	if info, err := os.Stat(outPath); err != nil || info.Size() == 0 {
		t.Fatalf("expected non-empty zip file at %q, err=%v", outPath, err)
	}
}

func TestCollectCrashDumpMetadataEdgesAndSymlinks(t *testing.T) {
	// 1. 空 dataDir 返回空切片
	if got := CollectCrashDumpMetadata("   ", 10); len(got) != 0 {
		t.Fatalf("expected empty slice for blank dataDir, got %d", len(got))
	}

	// 2. limit <= 0 默认 10 条，超过 10 份按时间倒序截断
	dir := t.TempDir()
	crashDir := filepath.Join(dir, "CrashDumps")
	if err := os.MkdirAll(crashDir, 0o755); err != nil {
		t.Fatalf("mkdir CrashDumps: %v", err)
	}
	baseTime := time.Date(2026, 4, 1, 0, 0, 0, 0, time.UTC)
	for i := 1; i <= 12; i++ {
		p := filepath.Join(crashDir, fmt.Sprintf("dotisle-crash-%02d.dmp", i))
		if err := os.WriteFile(p, []byte("MDMP"), 0o600); err != nil {
			t.Fatalf("write dump %d: %v", i, err)
		}
		ts := baseTime.Add(time.Duration(i) * time.Second)
		_ = os.Chtimes(p, ts, ts)
	}
	got := CollectCrashDumpMetadata(dir, 0)
	if len(got) != 10 {
		t.Fatalf("expected default limit 10, got %d", len(got))
	}
	if got[0].Name != "dotisle-crash-12.dmp" || got[9].Name != "dotisle-crash-03.dmp" {
		t.Fatalf("unexpected newest-first truncation order: first=%s last=%s", got[0].Name, got[9].Name)
	}

	// 3. 符号链接 .dmp 文件跳过 & 符号链接 CrashDumps 目录拒绝
	secretFile := filepath.Join(dir, "secret.txt")
	if err := os.WriteFile(secretFile, []byte("SECRET"), 0o600); err != nil {
		t.Fatalf("write secret: %v", err)
	}
	symDump := filepath.Join(crashDir, "zzz-symlink.dmp")
	if err := os.Symlink(secretFile, symDump); err != nil {
		if runtime.GOOS == "windows" {
			t.Skipf("symlink creation requires elevated privilege on Windows: %v", err)
		}
		t.Fatalf("create symlink .dmp: %v", err)
	}
	for _, d := range CollectCrashDumpMetadata(dir, 20) {
		if d.Name == "zzz-symlink.dmp" {
			t.Fatalf("symlink .dmp must be skipped")
		}
	}

	symRoot := t.TempDir()
	if err := os.Symlink(crashDir, filepath.Join(symRoot, "CrashDumps")); err != nil {
		if runtime.GOOS == "windows" {
			t.Skipf("directory symlink creation requires elevated privilege on Windows: %v", err)
		}
		t.Fatalf("create symlink CrashDumps dir: %v", err)
	}
	if gotSym := CollectCrashDumpMetadata(symRoot, 10); len(gotSym) != 0 {
		t.Fatalf("expected symlink CrashDumps dir to be rejected, got %d", len(gotSym))
	}
}

func TestWriteBundleToFileJsonAndSymlinkGuards(t *testing.T) {
	dir := t.TempDir()
	fixedNow := time.Date(2026, 4, 10, 12, 0, 0, 0, time.UTC)
	bundle := BuildBundle(BundleInput{
		AppVersion: "6.0.0",
		DataDir:    dir,
		Now:        fixedNow,
		Offline:    true,
	})

	// 1. 空目录报错
	if _, err := WriteBundleToFile("   ", "json", bundle); err == nil {
		t.Fatalf("expected error for blank output dir")
	}

	// 2. format="json" 正常落盘且可解析
	diagDir := filepath.Join(dir, "Diagnostics")
	jsonPath, err := WriteBundleToFile(diagDir, "json", bundle)
	if err != nil {
		t.Fatalf("WriteBundleToFile json failed: %v", err)
	}
	if !strings.HasSuffix(jsonPath, ".json") {
		t.Fatalf("expected .json path, got %q", jsonPath)
	}
	raw, err := os.ReadFile(jsonPath)
	if err != nil {
		t.Fatalf("read json bundle: %v", err)
	}
	var parsed DiagnosticBundle
	if err := json.Unmarshal(raw, &parsed); err != nil {
		t.Fatalf("invalid json bundle: %v", err)
	}
	if !parsed.Redacted || !parsed.Offline {
		t.Fatalf("expected redacted=true and offline=true, got %+v", parsed)
	}

	// 3. 输出目录为符号链接拒绝
	realTarget := filepath.Join(dir, "real_out")
	if err := os.MkdirAll(realTarget, 0o755); err != nil {
		t.Fatalf("mkdir real_out: %v", err)
	}
	symDiagDir := filepath.Join(dir, "SymDiagnostics")
	if err := os.Symlink(realTarget, symDiagDir); err != nil {
		if runtime.GOOS == "windows" {
			t.Skipf("symlink creation requires elevated privilege on Windows: %v", err)
		}
		t.Fatalf("symlink output dir: %v", err)
	}
	if _, err := WriteBundleToFile(symDiagDir, "zip", bundle); err == nil {
		t.Fatalf("expected WriteBundleToFile to reject symlink output dir")
	}

	// 4. 目标文件为符号链接拒绝且目标文件不被覆写
	protected := filepath.Join(dir, "protected.txt")
	if err := os.WriteFile(protected, []byte("DO_NOT_OVERWRITE"), 0o600); err != nil {
		t.Fatalf("write protected file: %v", err)
	}
	targetDir := filepath.Join(dir, "TargetSymDir")
	if err := os.MkdirAll(targetDir, 0o755); err != nil {
		t.Fatalf("mkdir targetDir: %v", err)
	}
	expectedName := fmt.Sprintf("dotisle-diagnostics-%s.json", fixedNow.UTC().Format("20060102-150405"))
	if err := os.Symlink(protected, filepath.Join(targetDir, expectedName)); err != nil {
		if runtime.GOOS == "windows" {
			t.Skipf("symlink creation requires elevated privilege on Windows: %v", err)
		}
		t.Fatalf("symlink target file: %v", err)
	}
	if _, err := WriteBundleToFile(targetDir, "json", bundle); err == nil {
		t.Fatalf("expected WriteBundleToFile to reject symlink target file")
	}
	after, err := os.ReadFile(protected)
	if err != nil || string(after) != "DO_NOT_OVERWRITE" {
		t.Fatalf("protected file behind symlink was modified: %q err=%v", string(after), err)
	}
}

func TestWriteBundleToFileConcurrentUniqueAndValid(t *testing.T) {
	dir := t.TempDir()
	diagDir := filepath.Join(dir, "Diagnostics")
	fixedNow := time.Date(2026, 12, 29, 6, 5, 42, 0, time.UTC)

	const workers = 24
	paths := make([]string, workers)
	errs := make([]error, workers)
	var wg sync.WaitGroup
	startGate := make(chan struct{})

	for i := 0; i < workers; i++ {
		wg.Add(1)
		go func(idx int) {
			defer wg.Done()
			<-startGate
			format := "zip"
			if idx%3 == 0 {
				format = "json"
			}
			bundle := BuildBundle(BundleInput{
				AppVersion: "6.0.0",
				DataDir:    dir,
				Now:        fixedNow,
				Offline:    true,
			})
			paths[idx], errs[idx] = WriteBundleToFile(diagDir, format, bundle)
		}(i)
	}
	close(startGate)
	wg.Wait()

	seen := make(map[string]struct{}, workers)
	for i := 0; i < workers; i++ {
		if errs[i] != nil {
			t.Fatalf("worker %d WriteBundleToFile failed: %v", i, errs[i])
		}
		p := paths[i]
		if _, dup := seen[p]; dup {
			t.Fatalf("concurrent WriteBundleToFile produced duplicate path %q", p)
		}
		seen[p] = struct{}{}

		if i%3 == 0 {
			raw, err := os.ReadFile(p)
			if err != nil {
				t.Fatalf("read exported json %q: %v", p, err)
			}
			var parsed DiagnosticBundle
			if err := json.Unmarshal(raw, &parsed); err != nil {
				t.Fatalf("invalid exported json %q: %v", p, err)
			}
		} else {
			zr, err := zip.OpenReader(p)
			if err != nil {
				t.Fatalf("open exported zip %q: %v", p, err)
			}
			if len(zr.File) != 5 {
				_ = zr.Close()
				t.Fatalf("exported zip %q has %d files, want 5", p, len(zr.File))
			}
			if err := zr.Close(); err != nil {
				t.Fatalf("close exported zip %q: %v", p, err)
			}
		}
	}

	entries, err := os.ReadDir(diagDir)
	if err != nil {
		t.Fatalf("readdir %q: %v", diagDir, err)
	}
	for _, entry := range entries {
		if strings.HasSuffix(entry.Name(), ".tmp") {
			t.Fatalf("leftover temp file found in diagnostics dir: %s", entry.Name())
		}
	}
	if len(entries) != workers {
		t.Fatalf("expected %d exported bundle files, got %d", workers, len(entries))
	}
}
