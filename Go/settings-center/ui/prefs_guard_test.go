package ui

import (
	"bytes"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"os"
	"path/filepath"
	"testing"
	"time"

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

func sha256HexUI(b []byte) string {
	sum := sha256.Sum256(b)
	return hex.EncodeToString(sum[:])
}

func TestSettingsJsonStateCImmutabilityInUI(t *testing.T) {
	cases := []struct {
		name string
		raw  []byte
	}{
		{"corrupt_json", []byte(`{"SettingsTheme":"Dark","CompactWidth":320`)},
		{"literal_null", []byte("null")},
		{"invalid_utf8", []byte("{\"SettingsTheme\":\"\xff\xfe\"}")},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			dir := t.TempDir()
			settingsPath := filepath.Join(dir, "settings.json")
			if err := os.WriteFile(settingsPath, tc.raw, 0o600); err != nil {
				t.Fatal(err)
			}
			beforeHash := sha256HexUI(tc.raw)

			app := &App{
				Prefs:     prefs.Default(),
				Data:      dir,
				Connected: false,
			}
			app.Prefs.Dark = true
			if app.savePrefs() {
				t.Fatalf("offline savePrefs must fail when settings.json is State C (%s)", tc.name)
			}
			if err := app.savePrefsErr(); err == nil {
				t.Fatalf("offline savePrefsErr must return error when settings.json is State C (%s)", tc.name)
			}
			app.pushNative("CompactWidth", 320.0)

			after, err := os.ReadFile(settingsPath)
			if err != nil {
				t.Fatal(err)
			}
			if afterHash := sha256HexUI(after); afterHash != beforeHash {
				t.Fatalf("State C settings.json overwritten (%s): before=%s after=%s", tc.name, beforeHash, afterHash)
			}
		})
	}
}

func TestSingleWriterOnlineVsOffline(t *testing.T) {
	// 1. Online: pushNative delegates settings.json strictly to C++ IPC and mirrors preferences.json only on success.
	dirOnline := t.TempDir()
	settingsPath := filepath.Join(dirOnline, "settings.json")
	prefsPath, _, _ := prefs.Paths(dirOnline)
	initialSettings := []byte(`{"SettingsTheme":"Light","CompactWidth":260}`)
	if err := os.WriteFile(settingsPath, initialSettings, 0o600); err != nil {
		t.Fatal(err)
	}
	initialHash := sha256HexUI(initialSettings)

	var ipcCalls []string
	app := &App{
		Prefs:     prefs.Default(),
		Data:      dirOnline,
		Connected: true,
		onApplyAsync: func(fn func()) {
			fn()
		},
		onAsyncRequest: func(name string, value any) (map[string]any, error) {
			ipcCalls = append(ipcCalls, name)
			return map[string]any{"success": true}, nil
		},
	}

	waitAsync := func() {
		deadline := time.Now().Add(3 * time.Second)
		for app.asyncRequests.Load() > 0 && time.Now().Before(deadline) {
			time.Sleep(5 * time.Millisecond)
		}
	}

	app.pushNative("SettingsTheme", "Dark")
	waitAsync()

	if len(ipcCalls) != 1 || ipcCalls[0] != "update" {
		t.Fatalf("expected 1 IPC update call online, got %v", ipcCalls)
	}
	// settings.json on disk must NOT be modified by Go while online.
	afterOnline, err := os.ReadFile(settingsPath)
	if err != nil {
		t.Fatal(err)
	}
	if sha256HexUI(afterOnline) != initialHash {
		t.Fatal("online pushNative must NOT write settings.json from Go")
	}
	// preferences.json must be mirrored after C++ returns success=true.
	if !app.Prefs.Dark {
		t.Fatal("expected Dark=true mirrored to in-memory Prefs after IPC success")
	}
	mirrored, err := prefs.Load(prefsPath)
	if err != nil {
		t.Fatalf("load mirrored preferences.json: %v", err)
	}
	// Note: prefs.Load syncs from settings.json if present, so check raw preferences.json directly.
	rawPrefs, err := os.ReadFile(prefsPath)
	if err != nil {
		t.Fatalf("read mirrored preferences.json: %v", err)
	}
	if !bytes.Contains(rawPrefs, []byte(`"dark": true`)) {
		t.Fatalf("expected dark:true mirrored to preferences.json, got %s (loaded=%+v)", string(rawPrefs), mirrored)
	}

	// 2. Online IPC failure must NOT mirror to preferences.json or touch settings.json.
	app.Prefs.Translation = true
	app.onAsyncRequest = func(name string, value any) (map[string]any, error) {
		return nil, errors.New("pipe disconnected")
	}
	app.pushNative("Translation", false)
	waitAsync()
	if !app.Prefs.Translation {
		t.Fatal("failed online IPC update must not mutate in-memory Prefs")
	}

	// 3. Online savePrefs / savePrefsErr must only write preferences.json, never settings.json.
	app.Prefs.Monet = false
	if !app.savePrefs() {
		t.Fatal("online savePrefs should succeed for preferences.json")
	}
	afterSavePrefs, err := os.ReadFile(settingsPath)
	if err != nil {
		t.Fatal(err)
	}
	if sha256HexUI(afterSavePrefs) != initialHash {
		t.Fatal("online savePrefs must NOT touch settings.json")
	}

	// 4. Offline: pushNative atomically persists settings.json when non-corrupt.
	dirOffline := t.TempDir()
	offApp := &App{
		Prefs:     prefs.Default(),
		Data:      dirOffline,
		Connected: false,
	}
	offApp.pushNative("CompactWidth", 340.0)
	loadedOff, err := prefs.LoadSettingsMap(dirOffline)
	if err != nil {
		t.Fatalf("offline LoadSettingsMap failed: %v", err)
	}
	if loadedOff["CompactWidth"] != 340.0 {
		t.Fatalf("offline pushNative did not persist CompactWidth=340, got %v", loadedOff["CompactWidth"])
	}
}

func TestOnlineMirrorOnlyUpdatesAcknowledgedKey(t *testing.T) {
	a := &App{Prefs: prefs.Default(), Connected: true, Data: t.TempDir(), State: map[string]any{
		"settings": map[string]any{"SettingsTheme": "Light", "Translation": false},
	}}
	a.mirrorSettingToPreferences("SettingsTheme", "Dark")
	a.mirrorSettingToPreferences("Translation", true)
	a.mirrorSettingToPreferences("CompactWidth", 320.0)
	if !a.Prefs.Dark || !a.Prefs.Translation {
		t.Fatal("stale state reverted an acknowledged setting")
	}
	path, _, _ := prefs.Paths(a.Data)
	saved, err := prefs.Load(path)
	if err != nil || !saved.Dark || !saved.Translation {
		t.Fatalf("lost acknowledged preferences: %v", err)
	}
}
