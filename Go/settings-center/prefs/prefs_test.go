package prefs

import (
	"os"
	"path/filepath"
	"testing"
)

func TestSaveCreatesDataDirectory(t *testing.T) {
	path := filepath.Join(t.TempDir(), "fresh", "Data", "preferences.json")
	p := Default()
	p.Dark = true
	if err := Save(path, &p); err != nil {
		t.Fatal(err)
	}
	got, err := Load(path)
	if err != nil || !got.Dark {
		t.Fatalf("saved preferences not restored: %v", err)
	}
}

func TestPartialBackgroundKeepsRustDefaults(t *testing.T) {
	path := filepath.Join(t.TempDir(), "preferences.json")
	if err := os.WriteFile(path, []byte(`{"schema":3,"backgrounds":[{"path":"image.png","enabled":true}]}`), 0600); err != nil {
		t.Fatal(err)
	}
	p, err := Load(path)
	if err != nil {
		t.Fatal(err)
	}
	if p.Backgrounds[0].Brightness != 1 || p.Backgrounds[0].Opacity != 0.3 {
		t.Fatalf("partial background lost defaults: %+v", p.Backgrounds[0])
	}
}

func TestUnreadablePreferencesReportsError(t *testing.T) {
	if _, err := Load(t.TempDir()); err == nil {
		t.Fatal("read failure must not be treated as a missing file")
	}
}

func TestMailNotifyMutedPersistenceAndLegacyDefault(t *testing.T) {
	dir := t.TempDir()
	path := filepath.Join(dir, "preferences.json")

	// 旧版配置不含 mailNotifyMuted 字段时默认开启（muted=false）
	if err := os.WriteFile(path, []byte(`{"schema":3,"dark":false}`), 0o600); err != nil {
		t.Fatal(err)
	}
	legacy, err := Load(path)
	if err != nil {
		t.Fatalf("load legacy prefs: %v", err)
	}
	if legacy.MailNotifyMuted {
		t.Fatal("legacy preferences without mailNotifyMuted should default to enabled (muted=false)")
	}

	// 关闭新邮件上岛（muted=true）并重新加载后保持 true
	legacy.MailNotifyMuted = true
	if err := Save(path, &legacy); err != nil {
		t.Fatalf("save muted=true: %v", err)
	}
	reloaded, err := Load(path)
	if err != nil {
		t.Fatalf("reload muted=true: %v", err)
	}
	if !reloaded.MailNotifyMuted {
		t.Fatal("MailNotifyMuted=true did not persist across reload")
	}

	// 恢复开启（muted=false）并重新加载后保持 false
	reloaded.MailNotifyMuted = false
	if err := Save(path, &reloaded); err != nil {
		t.Fatalf("save muted=false: %v", err)
	}
	reloaded2, err := Load(path)
	if err != nil {
		t.Fatalf("reload muted=false: %v", err)
	}
	if reloaded2.MailNotifyMuted {
		t.Fatal("MailNotifyMuted=false did not persist across reload")
	}
}
