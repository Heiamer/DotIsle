package prefs

import (
	"bytes"
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func buildValidBackupBytesWithDataFiles(t *testing.T, dataFiles map[string]any) []byte {
	t.Helper()
	settings := DefaultIslandSettingsMap()
	checksum := ComputeBackupPayloadChecksum(settings, nil, nil, dataFiles)
	doc := map[string]any{
		"schemaVersion": MigrationSchemaVersion,
		"appVersion":    MigrationAppVersion,
		"exportedAt":    "2026-05-01T00:00:00Z",
		"checksum":      checksum,
		"settings":      settings,
	}
	if dataFiles != nil {
		doc["dataFiles"] = dataFiles
	}
	raw, err := json.Marshal(doc)
	if err != nil {
		t.Fatalf("marshal valid backup failed: %v", err)
	}
	return raw
}

func TestReadExternalBackupFileLimitedSecurityGuards(t *testing.T) {
	tmp := t.TempDir()

	// 1. 普通合法文件读取成功
	regularPath := filepath.Join(tmp, "regular.json")
	if err := os.WriteFile(regularPath, []byte(`{"ok":true}`), 0o600); err != nil {
		t.Fatalf("write regular file: %v", err)
	}
	got, err := readExternalBackupFileLimited(regularPath, 1024)
	if err != nil || string(got) != `{"ok":true}` {
		t.Fatalf("expected regular file read success, got len=%d err=%v", len(got), err)
	}

	// 2. 符号链接必须拒绝
	symlinkPath := filepath.Join(tmp, "link.json")
	if symErr := os.Symlink(regularPath, symlinkPath); symErr == nil {
		if _, err := readExternalBackupFileLimited(symlinkPath, 1024); err == nil {
			t.Fatal("expected symlink backup file to be rejected")
		}
	}

	// 3. 目录等非常规文件必须拒绝
	subDir := filepath.Join(tmp, "not-a-file")
	if err := os.MkdirAll(subDir, 0o755); err != nil {
		t.Fatalf("mkdir subdir: %v", err)
	}
	if _, err := readExternalBackupFileLimited(subDir, 1024); err == nil || !strings.Contains(err.Error(), "普通文件") {
		t.Fatalf("expected directory to be rejected as non-regular file, got: %v", err)
	}

	// 4. 不存在路径必须返回错误
	if _, err := readExternalBackupFileLimited(filepath.Join(tmp, "missing.json"), 1024); err == nil {
		t.Fatal("expected missing path to return error")
	}

	// 5. 恰好等于 16 MB 允许通过，16 MB + 1 字节必须截断拒绝
	exactPath := filepath.Join(tmp, "exact-16mb.bin")
	if err := os.WriteFile(exactPath, bytes.Repeat([]byte{'a'}, MaxBackupBytes), 0o600); err != nil {
		t.Fatalf("write exact 16MB file: %v", err)
	}
	exactData, err := readExternalBackupFileLimited(exactPath, MaxBackupBytes)
	if err != nil || len(exactData) != MaxBackupBytes {
		t.Fatalf("expected exact 16MB read success, got len=%d err=%v", len(exactData), err)
	}

	overPath := filepath.Join(tmp, "over-16mb.bin")
	if err := os.WriteFile(overPath, bytes.Repeat([]byte{'b'}, MaxBackupBytes+1), 0o600); err != nil {
		t.Fatalf("write 16MB+1 file: %v", err)
	}
	if _, err := readExternalBackupFileLimited(overPath, MaxBackupBytes); err == nil || !strings.Contains(err.Error(), "16 MB") {
		t.Fatalf("expected 16MB+1 file to be rejected with size limit error, got: %v", err)
	}
}

func TestInspectBackupFilePrecheckAndValidation(t *testing.T) {
	tmp := t.TempDir()

	// 1. 空路径拒绝
	if _, err := InspectBackupFile("   "); err == nil {
		t.Fatal("expected empty path to be rejected")
	}

	// 2. 不存在路径拒绝
	if _, err := InspectBackupFile(filepath.Join(tmp, "nonexistent.json")); err == nil {
		t.Fatal("expected nonexistent path to be rejected")
	}

	// 3. 合法带 dataFiles 备份解析摘要成功
	validPath := filepath.Join(tmp, "valid-with-datafiles.json")
	validBytes := buildValidBackupBytesWithDataFiles(t, map[string]any{
		"todos.json":  []any{},
		"timers.json": map[string]any{"items": []any{}},
	})
	if err := os.WriteFile(validPath, validBytes, 0o600); err != nil {
		t.Fatalf("write valid backup: %v", err)
	}
	preview, err := InspectBackupFile(validPath)
	if err != nil {
		t.Fatalf("expected valid backup inspect success, got: %v", err)
	}
	if preview.Path != validPath {
		t.Fatalf("expected preview.Path=%q, got %q", validPath, preview.Path)
	}
	if preview.DataFileCount != 2 {
		t.Fatalf("expected DataFileCount=2, got %d", preview.DataFileCount)
	}
	if preview.AppVersion != MigrationAppVersion {
		t.Fatalf("expected AppVersion=%q, got %q", MigrationAppVersion, preview.AppVersion)
	}

	// 4. 符号链接指向合法备份仍必须拒绝
	linkPath := filepath.Join(tmp, "symlink-valid.json")
	if symErr := os.Symlink(validPath, linkPath); symErr == nil {
		if _, err := InspectBackupFile(linkPath); err == nil {
			t.Fatal("expected InspectBackupFile to reject symlink")
		}
	}

	// 5. 篡改校验和必须拒绝
	tampered := bytes.Replace(validBytes, []byte(`"todos.json":[]`), []byte(`"todos.json":[1]`), 1)
	tamperedPath := filepath.Join(tmp, "tampered.json")
	if err := os.WriteFile(tamperedPath, tampered, 0o600); err != nil {
		t.Fatalf("write tampered backup: %v", err)
	}
	if _, err := InspectBackupFile(tamperedPath); err == nil || !strings.Contains(err.Error(), "校验和") {
		t.Fatalf("expected checksum mismatch error, got: %v", err)
	}

	// 6. 非白名单 dataFiles 文件名必须拒绝
	badKeyPath := filepath.Join(tmp, "bad-datafiles.json")
	badKeyBytes := buildValidBackupBytesWithDataFiles(t, map[string]any{
		"../settings.json": map[string]any{},
	})
	if err := os.WriteFile(badKeyPath, badKeyBytes, 0o600); err != nil {
		t.Fatalf("write bad dataFiles backup: %v", err)
	}
	if _, err := InspectBackupFile(badKeyPath); err == nil || !strings.Contains(err.Error(), "不允许迁移") {
		t.Fatalf("expected disallowed dataFiles key rejection, got: %v", err)
	}
}
