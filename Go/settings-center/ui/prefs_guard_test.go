package ui

import (
	"bytes"
	"os"
	"path/filepath"
	"testing"

	"dotisle/settings/prefs"
)

func TestStartupSettingsBOMAndNullRoot(t *testing.T) {
	dir := t.TempDir()
	bomSettings := append([]byte{0xEF, 0xBB, 0xBF}, []byte(`{"StartupSignatureEnabled":false,"WidgetSystemEnabled":false}`)...)
	if err := os.WriteFile(filepath.Join(dir, "settings.json"), bomSettings, 0o600); err != nil {
		t.Fatal(err)
	}
	app := &App{Data: dir}
	app.LoadStartupSettings()
	if app.startupSignatureEnabled {
		t.Fatal("expected StartupSignatureEnabled=false to be parsed with UTF-8 BOM")
	}
	if !app.startupWidgetsOff {
		t.Fatal("expected WidgetSystemEnabled=false to be parsed with UTF-8 BOM")
	}

	dirNull := t.TempDir()
	if err := os.WriteFile(filepath.Join(dirNull, "settings.json"), []byte("null"), 0o600); err != nil {
		t.Fatal(err)
	}
	appNull := &App{Data: dirNull}
	appNull.LoadStartupSettings()
	if !appNull.startupSignatureEnabled {
		t.Fatal("null settings.json should keep default startupSignatureEnabled=true")
	}
}

func TestAppSavePrefsBlockedInStateC(t *testing.T) {
	for _, tc := range []struct {
		name string
		raw  []byte
	}{
		{"corrupt_json", []byte(`{"schema":3,"dark":true`)},
		{"future_schema_99", []byte(`{"schema":99,"dark":true}`)},
	} {
		t.Run(tc.name, func(t *testing.T) {
			dir := t.TempDir()
			prefsPath, _, _ := prefs.Paths(dir)
			if err := os.WriteFile(prefsPath, tc.raw, 0o600); err != nil {
				t.Fatal(err)
			}
			p, _, err := prefs.LoadWithRecovery(prefsPath)
			if err == nil {
				t.Fatalf("expected load error for %s", tc.name)
			}
			app := &App{
				Prefs:         p,
				PrefsReadOnly: prefs.IsCorrupt(prefsPath),
				PrefsLoadErr:  err,
				Data:          dir,
				onCommand:     func(string, any) {},
			}
			beforeDark := app.Prefs.Dark
			app.toggleDark()
			if app.Prefs.Dark != beforeDark {
				t.Fatalf("read-only toggleDark must roll back in-memory Dark to %v, got %v", beforeDark, app.Prefs.Dark)
			}
			if app.savePrefs() {
				t.Fatal("expected savePrefs to report false in State C")
			}
			if saveErr := app.savePrefsErr(); saveErr == nil {
				t.Fatalf("expected savePrefsErr to fail in State C (%s)", tc.name)
			}
			after, readErr := os.ReadFile(prefsPath)
			if readErr != nil {
				t.Fatal(readErr)
			}
			if !bytes.Equal(after, tc.raw) {
				t.Fatalf("State C preferences.json was overwritten: got %q want %q", after, tc.raw)
			}
		})
	}
}

func TestReloadProtectedPrefsAfterExternalFix(t *testing.T) {
	dir := t.TempDir()
	prefsPath, _, _ := prefs.Paths(dir)
	badRaw := []byte(`{"schema":3,"dark":true`)
	if err := os.WriteFile(prefsPath, badRaw, 0o600); err != nil {
		t.Fatal(err)
	}
	p, _, loadErr := prefs.LoadWithRecovery(prefsPath)
	if loadErr == nil || !prefs.IsCorrupt(prefsPath) {
		t.Fatal("expected corrupt preferences.json to enter corrupt read-only guard")
	}
	app := &App{
		Prefs:         p,
		PrefsReadOnly: true,
		PrefsLoadErr:  loadErr,
		Data:          dir,
		onCommand:     func(string, any) {},
	}
	// Reload while still corrupt fails without mutating in-memory prefs or dropping the guard.
	before := app.Prefs
	if err := app.reloadProtectedPrefs(); err == nil {
		t.Fatal("expected reloadProtectedPrefs to fail while file still corrupt")
	}
	if !app.PrefsReadOnly || app.Prefs.Dark != before.Dark || app.Prefs.Monet != before.Monet || app.Prefs.Schema != before.Schema {
		t.Fatal("failed reload must keep read-only flag and original in-memory prefs")
	}

	// User repairs the file externally; explicit reload recovers in-process without restart.
	goodRaw := []byte(`{"schema":3,"dark":true,"monet":false}`)
	if err := os.WriteFile(prefsPath, goodRaw, 0o600); err != nil {
		t.Fatal(err)
	}
	app.overview.loaded = true
	app.layoutLoaded = true
	app.islandDraft.loaded = true
	if err := app.reloadProtectedPrefs(); err != nil {
		t.Fatalf("reloadProtectedPrefs failed after external repair: %v", err)
	}
	if app.PrefsReadOnly || app.PrefsLoadErr != nil || prefs.IsCorrupt(prefsPath) {
		t.Fatal("expected read-only guard cleared after successful reload")
	}
	if !app.Prefs.Dark || app.Prefs.Monet {
		t.Fatalf("reloaded prefs did not pick up external edits: dark=%v monet=%v", app.Prefs.Dark, app.Prefs.Monet)
	}
	if app.overview.loaded || app.layoutLoaded || app.islandDraft.loaded {
		t.Fatal("expected local store loaded flags to reset for reload on next access")
	}
	app.Prefs.Dark = false
	if !app.savePrefs() {
		t.Fatal("expected savePrefs to succeed after read-only guard cleared")
	}
	saved, err := prefs.Load(prefsPath)
	if err != nil {
		t.Fatal(err)
	}
	if saved.Dark {
		t.Fatal("expected saved preferences to persist post-reload edit")
	}
}
