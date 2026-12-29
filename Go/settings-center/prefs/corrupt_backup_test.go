package prefs

import (
	"bytes"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
	"time"
)

func TestInvalidUTF8AndTruncatedPrefsNeverSilentlyOverwritten(t *testing.T) {
	cases := []struct {
		name string
		raw  []byte
	}{
		{"truncated_json", []byte(`{"schema":3,"dark":true,"monet":`)},
		{"invalid_utf8_in_string", []byte("{\"schema\":3,\"controlCenterTheme\":\"bad\xff\xfeutf8\"}")},
		{"binary_garbage", []byte{0x00, 0xFF, 0xFE, 0x80, 0x99}},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			path := filepath.Join(t.TempDir(), "preferences.json")
			if err := os.WriteFile(path, tc.raw, 0o600); err != nil {
				t.Fatal(err)
			}
			_, _, err := LoadWithRecovery(path)
			if err == nil {
				t.Fatalf("expected load error for %s", tc.name)
			}
			st, ok := GetCorruptState(path)
			if !ok || st.Reason == "" || st.DetectedAt.IsZero() {
				t.Fatalf("expected retained CorruptState for %s, got ok=%v st=%+v", tc.name, ok, st)
			}

			// Unconfirmed Save must be refused and original bytes untouched.
			p := Default()
			p.Dark = true
			if saveErr := Save(path, &p); saveErr == nil {
				t.Fatalf("unconfirmed Save must fail on corrupt file (%s)", tc.name)
			}
			after, readErr := os.ReadFile(path)
			if readErr != nil {
				t.Fatal(readErr)
			}
			if !bytes.Equal(after, tc.raw) {
				t.Fatalf("corrupt preferences.json was silently overwritten: got %x want %x", after, tc.raw)
			}

			// Confirmed overwrite must back up corrupt bytes to .corrupt.<ts>.bak first.
			backupPath, err := SaveConfirmedOverwrite(path, &p)
			if err != nil {
				t.Fatalf("SaveConfirmedOverwrite failed: %v", err)
			}
			if !strings.Contains(filepath.Base(backupPath), "preferences.json.corrupt.") || !strings.HasSuffix(backupPath, ".bak") {
				t.Fatalf("unexpected backup filename: %s", backupPath)
			}
			bakBytes, err := os.ReadFile(backupPath)
			if err != nil {
				t.Fatalf("backup file unreadable: %v", err)
			}
			if !bytes.Equal(bakBytes, tc.raw) {
				t.Fatalf("backup bytes do not match original corrupt file")
			}
			if IsCorrupt(path) {
				t.Fatalf("corrupt guard should be cleared after confirmed backup+overwrite")
			}
			reloaded, err := Load(path)
			if err != nil || !reloaded.Dark {
				t.Fatalf("expected clean reload after confirmed overwrite: got %+v err=%v", reloaded, err)
			}
		})
	}
}

func TestBackupCorruptFileCollisionSafeAndReadOnlyDirAbort(t *testing.T) {
	dir := t.TempDir()
	path := filepath.Join(dir, "preferences.json")
	raw := []byte(`{"schema":3,"broken":`)
	if err := os.WriteFile(path, raw, 0o600); err != nil {
		t.Fatal(err)
	}
	_, _, _ = LoadWithRecovery(path)
	ts := time.Date(2026, 12, 25, 8, 30, 0, 123000000, time.UTC)

	bak1, err := BackupCorruptFile(path, ts)
	if err != nil {
		t.Fatal(err)
	}
	bak2, err := BackupCorruptFile(path, ts)
	if err != nil {
		t.Fatal(err)
	}
	if bak1 == bak2 {
		t.Fatalf("expected distinct backup paths for same-millisecond backups, both were %q", bak1)
	}

	if runtime.GOOS != "windows" && os.Geteuid() != 0 {
		roDir := filepath.Join(t.TempDir(), "ro")
		if err := os.MkdirAll(roDir, 0o700); err != nil {
			t.Fatal(err)
		}
		roPath := filepath.Join(roDir, "preferences.json")
		if err := os.WriteFile(roPath, raw, 0o600); err != nil {
			t.Fatal(err)
		}
		_, _, _ = LoadWithRecovery(roPath)
		if err := os.Chmod(roDir, 0o500); err != nil {
			t.Fatal(err)
		}
		defer os.Chmod(roDir, 0o700)

		p := Default()
		if _, err := SaveConfirmedOverwrite(roPath, &p); err == nil {
			t.Fatal("expected SaveConfirmedOverwrite to fail when backup cannot be written in read-only directory")
		}
		stillRaw, err := os.ReadFile(roPath)
		if err != nil || !bytes.Equal(stillRaw, raw) {
			t.Fatalf("original file must stay intact when backup fails")
		}
	}
}

func TestStrictUTF8RejectionInParseExportAndImportBackup(t *testing.T) {
	badCases := []struct {
		name string
		raw  []byte
	}{
		{"invalid_utf8_fffe", []byte{0x7b, 0x22, 0x44, 0x69, 0x73, 0x70, 0x6c, 0x61, 0x79, 0x22, 0x3a, 0x22, 0xff, 0xfe, 0x22, 0x7d}},
		{"gbk_chinese", []byte{0x7b, 0x22, 0x44, 0x69, 0x73, 0x70, 0x6c, 0x61, 0x79, 0x22, 0x3a, 0x22, 0xd6, 0xf7, 0xc6, 0xc1, 0x22, 0x7d}},
	}
	for _, tc := range badCases {
		t.Run(tc.name, func(t *testing.T) {
			if _, err := parseJSONStrict(tc.raw); err == nil {
				t.Fatalf("parseJSONStrict accepted invalid UTF-8 bytes (%s)", tc.name)
			}

			// ExportConfigBackup must reject settings.json containing invalid UTF-8 bytes.
			dir := t.TempDir()
			settingsPath := filepath.Join(dir, "settings.json")
			if err := os.WriteFile(settingsPath, tc.raw, 0o644); err != nil {
				t.Fatal(err)
			}
			if _, err := LoadSettingsMap(dir); err == nil {
				t.Fatalf("LoadSettingsMap accepted invalid UTF-8 (%s)", tc.name)
			}
			if _, err := ExportConfigBackup(dir, "", ExportBackupOptions{}); err == nil {
				t.Fatalf("ExportConfigBackup accepted invalid UTF-8 settings.json (%s)", tc.name)
			}
			after, err := os.ReadFile(settingsPath)
			if err != nil || !bytes.Equal(after, tc.raw) {
				t.Fatalf("original settings.json was mutated during failed ExportConfigBackup (%s)", tc.name)
			}

			// ImportConfigBackupBytes must reject backup payload containing invalid UTF-8 bytes.
			dstDir := t.TempDir()
			if _, err := ImportConfigBackupBytes(dstDir, tc.raw, 0); err == nil {
				t.Fatalf("ImportConfigBackupBytes accepted invalid UTF-8 payload (%s)", tc.name)
			}
		})
	}
}
