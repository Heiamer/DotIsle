package ui

import (
	"encoding/json"
	"os"
	"path/filepath"
	"testing"
	"time"

	"dotisle/settings/i18n"
	"dotisle/settings/prefs"
	"github.com/egoist/mygo/ui"
)

func TestNavigateRouteSupportsAllControlCenterPages(t *testing.T) {
	app := newTestApp(t)
	app.State["aiQuota"] = map[string]any{
		"settings": map[string]any{"enabled": true},
	}

	cases := []struct {
		route   string
		wantPg  int
		wantTab uint8
	}{
		{"overview", PageOverview60, 0},
		{"island", PageIsland60, 0},
		{"widgets", PageWidgets, 0},
		{"quota", PageQuota60, 0},
		{"ai-quota", PageQuota60, 0},
		{"ai_session", PageQuota60, 0},
		{"calendar", PageSettings, tabCalendarSync},
		{"calendar-sync", PageSettings, tabCalendarSync},
		{"backup", PageSettings, tabConfigBackup},
		{"config-backup", PageSettings, tabConfigBackup},
		{"notifications", PageNotifications, 0},
		{"im", PageSettings, 2},
		{"plugins", PagePlugins, 0},
		{"multi-monitor", PageIsland60, 0},
		{"todos", PageFocus60, 0},
	}
	for _, tc := range cases {
		app.NavigateRoute(tc.route)
		if app.Page != tc.wantPg {
			t.Errorf("NavigateRoute(%q): Page = %d, want %d", tc.route, app.Page, tc.wantPg)
		}
		if tc.wantPg == PageSettings && app.SettingsTab != tc.wantTab {
			t.Errorf("NavigateRoute(%q): SettingsTab = %d, want %d", tc.route, app.SettingsTab, tc.wantTab)
		}
	}
}

func TestAiSessionMonitorWiringAndIPC(t *testing.T) {
	app := newTestApp(t)
	var cmds []string
	var payloads []map[string]any
	app.onCommand = func(name string, value any) {
		cmds = append(cmds, name)
		if m, ok := value.(map[string]any); ok {
			payloads = append(payloads, m)
		}
	}

	cfg := app.aiSessionConfig()
	cfg.ClaudeCode = false
	cfg.AutoHideCompletedSeconds = 45
	app.saveAiSessionConfig(cfg)

	if len(cmds) != 1 || cmds[0] != "aiSessionConfigure" {
		t.Fatalf("expected aiSessionConfigure command, got %v", cmds)
	}
	if payloads[0]["claudeCode"] != false || payloads[0]["autoHideCompletedSeconds"] != 45 {
		t.Fatalf("unexpected aiSessionConfigure payload: %#v", payloads[0])
	}

	// Render panel with an awaiting-approval session using C++ aiSessionSnapshot() object shape.
	app.Connected = true
	app.State["aiSessions"] = map[string]any{
		"settings": prefs.DefaultAiSessionMonitor().ToMap(),
		"status":   "awaiting_approval",
		"summary": map[string]any{
			"total":            1,
			"active":           1,
			"awaitingApproval": 1,
		},
		"sessions": []any{
			map[string]any{
				"id":         "sess-1",
				"provider":   "Claude Code",
				"status":     "awaiting_approval",
				"approvalId": "appr-1",
				"title":      "Refactor build.go",
				"workspace":  `C:\repo\dotisle`,
				"summary":    "Run go test",
				"hwnd":       float64(12345),
			},
		},
	}
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	tt := ui.NewTester(func(c *ui.Context) {
		app.aiSessionMonitorBody(c, &app.Palette, 0, 0, 760)
	}, 760, 1200)
	tt.Frame()
	if err := tt.Click(i18n.T("center.ai_session.approve")); err != nil {
		t.Fatalf("click approve: %v", err)
	}
	tt.Frame()
	if err := tt.Click(i18n.T("center.ai_session.focus_window")); err != nil {
		t.Fatalf("click focus_window: %v", err)
	}
	tt.Frame()

	seenApproval, seenFocus := false, false
	for _, c := range cmds {
		if c == "aiSessionApprovalDecision" {
			seenApproval = true
		}
		if c == "aiSessionFocusWindow" {
			seenFocus = true
		}
	}
	if !seenApproval || !seenFocus {
		t.Fatalf("expected approval & focus IPC commands, got %v", cmds)
	}
}

func TestLiveAiSessionsSnapshotShapes(t *testing.T) {
	// 1. Nil State must not panic and returns empty slice.
	app := &App{}
	if got := app.liveAiSessions(); len(got) != 0 {
		t.Fatalf("nil State: got %d sessions, want 0", len(got))
	}

	// 2. C++ nested object shape with malformed entries skipped.
	app.State = map[string]any{
		"aiSessions": map[string]any{
			"settings": map[string]any{"enabled": true},
			"summary":  map[string]any{"total": 2},
			"status":   "running",
			"sessions": []any{
				map[string]any{"id": "s1", "provider": "Codex"},
				"malformed-entry",
				42,
				map[string]any{"id": "s2", "provider": "Claude Code"},
			},
		},
	}
	got := app.liveAiSessions()
	if len(got) != 2 || got[0]["id"] != "s1" || got[1]["id"] != "s2" {
		t.Fatalf("nested object shape: got %#v, want 2 sessions [s1, s2]", got)
	}

	// 3. Empty nested sessions array.
	app.State["aiSessions"] = map[string]any{
		"settings": map[string]any{"enabled": true},
		"sessions": []any{},
	}
	if got := app.liveAiSessions(); len(got) != 0 {
		t.Fatalf("empty nested sessions: got %d, want 0", len(got))
	}

	// 4. Bare []any fallback compatibility.
	app.State["aiSessions"] = []any{
		map[string]any{"id": "legacy-1"},
		"ignored",
	}
	got = app.liveAiSessions()
	if len(got) != 1 || got[0]["id"] != "legacy-1" {
		t.Fatalf("bare []any fallback: got %#v, want [legacy-1]", got)
	}
}

func TestImAggregatorAndFileShelfWiring(t *testing.T) {
	app := newTestApp(t)
	var cmds []string
	var lastPayload map[string]any
	app.onCommand = func(name string, value any) {
		cmds = append(cmds, name)
		lastPayload, _ = value.(map[string]any)
	}

	im := app.imAggregatorConfig()
	im.DingTalkEnabled = true
	im.FeishuEnabled = true
	im.UiaBodyCapture = true
	im.PrivacyMode = true
	im.MergeWindowSeconds = 45
	app.saveImAggregatorConfig(im)

	if len(cmds) != 1 || cmds[0] != "imAggregatorConfigure" {
		t.Fatalf("expected imAggregatorConfigure, got %v", cmds)
	}
	if lastPayload["dingTalkEnabled"] != true || lastPayload["feishuEnabled"] != true ||
		lastPayload["uiaBodyCapture"] != true || lastPayload["privacyMode"] != true {
		t.Fatalf("unexpected imAggregatorConfigure payload: %#v", lastPayload)
	}

	fs := app.fileShelfConfig()
	fs.Mode = "move"
	fs.MaxItems = 64
	app.saveFileShelfConfig(fs)
	if cmds[len(cmds)-1] != "setShelfConfig" || lastPayload["mode"] != "move" || lastPayload["maxItems"] != 64 || lastPayload["showPreviewBadge"] != true {
		t.Fatalf("unexpected setShelfConfig command/payload: %v %#v", cmds, lastPayload)
	}
}

func TestSavePrefsSkipsOverwriteWhenInvalidPrefs(t *testing.T) {
	app := newTestApp(t)
	app.Data = t.TempDir()
	app.InvalidPrefs = true
	prefsPath, _, _ := prefs.Paths(app.Data)
	corrupt := []byte("{broken preferences json")
	if err := os.WriteFile(prefsPath, corrupt, 0o600); err != nil {
		t.Fatal(err)
	}
	app.Prefs.Dark = true
	app.savePrefs()

	got, err := os.ReadFile(prefsPath)
	if err != nil {
		t.Fatal(err)
	}
	if string(got) != string(corrupt) {
		t.Fatalf("corrupted preferences.json was overwritten: got %q, want %q", got, corrupt)
	}
}

func TestLoadStartupSettingsWithUTF8BOM(t *testing.T) {
	app := newTestApp(t)
	app.Data = t.TempDir()
	app.startupSettingsLoaded = false
	raw := append([]byte{0xEF, 0xBB, 0xBF}, []byte(`{"StartupSignatureEnabled":false,"WidgetSystemEnabled":false}`)...)
	if err := os.WriteFile(filepath.Join(app.Data, "settings.json"), raw, 0o600); err != nil {
		t.Fatal(err)
	}
	app.LoadStartupSettings()
	if app.startupSignatureEnabled || !app.startupWidgetsOff {
		t.Fatalf("LoadStartupSettings with UTF-8 BOM failed: sig=%v widgetsOff=%v", app.startupSignatureEnabled, app.startupWidgetsOff)
	}
}

func TestCalendarSyncWiringAndValidation(t *testing.T) {
	app := newTestApp(t)
	var cmds []string
	var lastPayload map[string]any
	app.onCommand = func(name string, value any) {
		cmds = append(cmds, name)
		lastPayload, _ = value.(map[string]any)
	}

	d := app.calendarDraft()
	d.name = "Team Cal"
	d.sourceType = "CalDav"
	d.url = "javascript:alert(1)"
	app.submitCalendarSource()
	if len(cmds) != 0 {
		t.Fatalf("expected invalid URL to be rejected without IPC, cmds=%v", cmds)
	}

	d.url = "https://caldav.example.com/team/"
	d.username = "alice"
	d.credentialRef = "wincred:team"
	app.submitCalendarSource()
	if len(cmds) != 1 || cmds[0] != "addCalendarSource" {
		t.Fatalf("expected addCalendarSource IPC, got %v", cmds)
	}
	if lastPayload["username"] != "alice" || lastPayload["credentialRef"] != "wincred:team" {
		t.Fatalf("unexpected addCalendarSource payload: %#v", lastPayload)
	}
}

func TestConfigBackupImportAndResetTriggerReloadSettings(t *testing.T) {
	prevLang := i18n.Locale()
	t.Cleanup(func() {
		i18n.SetLanguage(prevLang)
	})
	app := newTestApp(t)
	app.Data = t.TempDir()
	settingsPath := filepath.Join(app.Data, "settings.json")
	if err := os.WriteFile(settingsPath, []byte(`{"ThemeMode":"Dark","IslandScale":1.2}`), 0o600); err != nil {
		t.Fatal(err)
	}

	var cmds []string
	app.onCommand = func(name string, value any) {
		cmds = append(cmds, name)
	}

	exportPath := filepath.Join(t.TempDir(), "export.json")
	if res := app.exportConfigBackupTo(exportPath); !res.Success {
		t.Fatalf("exportConfigBackupTo failed: %+v", res)
	}
	if res := app.importConfigBackupFrom(exportPath); !res.Success {
		t.Fatalf("importConfigBackupFrom failed: %+v", res)
	}
	if res := app.executeFactoryReset(); !res.Success {
		t.Fatalf("executeFactoryReset failed: %+v", res)
	}

	reloadCount := 0
	for _, c := range cmds {
		if c == "reloadSettings" {
			reloadCount++
		}
	}
	if reloadCount != 2 {
		t.Fatalf("expected 2 reloadSettings IPC calls (import + reset), got %d (%v)", reloadCount, cmds)
	}
}

func TestMultiMonitorAndLightweightPluginsWiring(t *testing.T) {
	app := newTestApp(t)
	app.Data = t.TempDir()
	pluginDir := filepath.Join(app.Data, "plugins", "demo-card")
	if err := os.MkdirAll(pluginDir, 0o755); err != nil {
		t.Fatal(err)
	}
	raw, _ := json.Marshal(map[string]any{
		"id":             "demo-card",
		"name":           "Demo Card",
		"version":        "1.0.0",
		"defaultEnabled": true,
	})
	if err := os.WriteFile(filepath.Join(pluginDir, "manifest.json"), raw, 0o644); err != nil {
		t.Fatal(err)
	}

	var cmds []string
	app.onCommand = func(name string, value any) {
		cmds = append(cmds, name)
	}

	mm := app.multiMonitorConfig()
	mm.Mode = "IndependentPerMonitor"
	app.saveMultiMonitorConfig(mm)
	app.saveMonitorPolicy(prefs.DefaultMonitorPolicy("DISPLAY1"))

	plugins := app.mergedLightweightPlugins()
	if len(plugins) != 1 || plugins[0].ID != "demo-card" {
		t.Fatalf("mergedLightweightPlugins = %+v, want demo-card", plugins)
	}

	app.Connected = true
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	tt := ui.NewTester(func(c *ui.Context) {
		app.lightweightPluginsSection(c, &app.Palette, 0, 0, 760)
	}, 760, 480)
	tt.Frame()
	if err := tt.Click(i18n.T("center.plugin_cards.reload")); err != nil {
		t.Fatalf("click reload plugins: %v", err)
	}
	tt.Frame()

	seenMM, seenPol, seenReload := false, false, false
	for _, c := range cmds {
		switch c {
		case "setMultiMonitorConfig":
			seenMM = true
		case "setMonitorPolicy":
			seenPol = true
		case "reloadPlugins":
			seenReload = true
		}
	}
	if !seenMM || !seenPol || !seenReload {
		t.Fatalf("missing expected IPC commands, got %v", cmds)
	}
}

func TestReduceMotionEnabledWiring(t *testing.T) {
	app := newTestApp(t)
	app.State["settings"] = map[string]any{
		"Animation":           true,
		"ReduceMotionEnabled": true,
	}
	if !app.reducedMotion() {
		t.Fatal("expected reducedMotion() == true when ReduceMotionEnabled=true")
	}
	pal := BuildPalette(&app.Prefs, app.settings(), app.State)
	if !pal.ReducedMotion {
		t.Fatal("expected BuildPalette.ReducedMotion == true when ReduceMotionEnabled=true")
	}

	// Legacy fallback when ReduceMotionEnabled is absent: uses !Animation.
	delete(app.settings(), "ReduceMotionEnabled")
	app.settings()["Animation"] = false
	if !app.reducedMotion() {
		t.Fatal("expected reducedMotion() == true when Animation=false and ReduceMotionEnabled is absent")
	}
	pal = BuildPalette(&app.Prefs, app.settings(), app.State)
	if !pal.ReducedMotion {
		t.Fatal("expected BuildPalette.ReducedMotion == true when Animation=false")
	}
}

func TestLanguageSyncGuardStartupAndImport(t *testing.T) {
	defer i18n.SetLanguage(i18n.LangZhCN)

	t.Run("LoadStartupSettingsReconcilesLanguage", func(t *testing.T) {
		app := newTestApp(t)
		app.Data = t.TempDir()
		app.Prefs.Language = i18n.LangZhCN
		if err := os.WriteFile(filepath.Join(app.Data, "settings.json"), []byte(`{"Language":"en-US"}`), 0o600); err != nil {
			t.Fatal(err)
		}
		app.startupSettingsLoaded = false
		app.LoadStartupSettings()
		if app.Prefs.Language != i18n.LangEnUS {
			t.Fatalf("Prefs.Language = %q, want %q", app.Prefs.Language, i18n.LangEnUS)
		}
		if got := i18n.Locale(); got != i18n.LangEnUS {
			t.Fatalf("i18n.Locale() = %q, want %q", got, i18n.LangEnUS)
		}
	})

	t.Run("ApplyPacketPersistsPrefsAndGuardsInFlightSwitch", func(t *testing.T) {
		app := newTestApp(t)
		app.Data = t.TempDir()
		app.Prefs.Language = i18n.LangZhCN
		i18n.SetLanguage(i18n.LangZhCN)

		// Active in-flight switch to en-US ignores stale zh-CN snapshot.
		app.Prefs.Language = i18n.LangEnUS
		i18n.SetLanguage(i18n.LangEnUS)
		app.pendingLang = i18n.LangEnUS
		app.pendingLangUntil = time.Now().Add(5 * time.Second)
		app.ApplyPacket(map[string]any{
			"settings": map[string]any{"Language": "zh-CN"},
		}, true, "")
		if app.Prefs.Language != i18n.LangEnUS || i18n.Locale() != i18n.LangEnUS {
			t.Fatalf("stale snapshot overwrote in-flight language: prefs=%q locale=%q", app.Prefs.Language, i18n.Locale())
		}

		// Matching snapshot clears guard.
		app.ApplyPacket(map[string]any{
			"settings": map[string]any{"Language": "en-US"},
		}, true, "")
		if app.pendingLang != "" {
			t.Fatalf("expected pendingLang to clear on matching snapshot, got %q", app.pendingLang)
		}

		// Subsequent non-stale snapshot updates Prefs.Language and persists preferences.json.
		app.ApplyPacket(map[string]any{
			"settings": map[string]any{"Language": "zh-CN"},
		}, true, "")
		if app.Prefs.Language != i18n.LangZhCN {
			t.Fatalf("Prefs.Language = %q, want %q", app.Prefs.Language, i18n.LangZhCN)
		}
		prefsPath, _, _ := prefs.Paths(app.Data)
		saved, err := prefs.Load(prefsPath)
		if err != nil {
			t.Fatalf("prefs.Load after ApplyPacket: %v", err)
		}
		if saved.Language != i18n.LangZhCN {
			t.Fatalf("persisted preferences.json Language = %q, want %q", saved.Language, i18n.LangZhCN)
		}
	})

	t.Run("ImportConfigBackupRefreshesLocaleBeforeToast", func(t *testing.T) {
		app := newTestApp(t)
		app.Data = t.TempDir()
		app.Prefs.Language = i18n.LangZhCN
		i18n.SetLanguage(i18n.LangZhCN)

		backupPath := filepath.Join(t.TempDir(), "en-backup.json")
		enSettings := prefs.DefaultIslandSettingsMap()
		enSettings["Language"] = "en-US"
		exp := prefs.ExportConfigBackup(app.Data, backupPath, enSettings, "test")
		if !exp.Success {
			t.Fatalf("ExportConfigBackup failed: %s", exp.Error)
		}

		res := app.importConfigBackupFrom(backupPath)
		if !res.Success {
			t.Fatalf("importConfigBackupFrom failed: %s", res.Error)
		}
		if app.Prefs.Language != i18n.LangEnUS || i18n.Locale() != i18n.LangEnUS {
			t.Fatalf("after backup import: prefs=%q locale=%q, want en-US", app.Prefs.Language, i18n.Locale())
		}
		if want := i18n.T("center.backup.import_ok"); app.backupStatusMsg != want {
			t.Fatalf("backupStatusMsg = %q, want %q", app.backupStatusMsg, want)
		}
	})
}

func TestExecuteFactoryResetRepairsCorruptPreferencesAndClearsPendingLang(t *testing.T) {
	prevLang := i18n.Locale()
	t.Cleanup(func() {
		i18n.SetLanguage(prevLang)
	})
	app := newTestApp(t)
	app.Data = t.TempDir()
	app.InvalidPrefs = true
	app.pendingLang = i18n.LangEnUS
	app.pendingLangUntil = time.Now().Add(5 * time.Second)

	var cmds []string
	app.onCommand = func(name string, _ any) {
		cmds = append(cmds, name)
	}

	prefsPath, _, _ := prefs.Paths(app.Data)
	corruptRaw := []byte("{corrupt preferences json")
	if err := os.WriteFile(prefsPath, corruptRaw, 0o600); err != nil {
		t.Fatal(err)
	}

	res := app.executeFactoryReset()
	if !res.Success {
		t.Fatalf("executeFactoryReset failed: %+v", res)
	}
	if app.InvalidPrefs {
		t.Fatalf("expected InvalidPrefs to be cleared after factory reset")
	}
	if app.pendingLang != "" || !app.pendingLangUntil.IsZero() {
		t.Fatalf("expected pendingLang guard to be cleared, got lang=%q until=%v", app.pendingLang, app.pendingLangUntil)
	}
	if len(app.errorHistory) != 0 {
		t.Fatalf("expected no error recorded after factory reset, got %+v", app.errorHistory)
	}

	loaded, err := prefs.Load(prefsPath)
	if err != nil {
		t.Fatalf("expected repaired valid preferences.json after factory reset, got err: %v", err)
	}
	if loaded.Language != prefs.Default().Language {
		t.Fatalf("repaired preferences Language = %q, want %q", loaded.Language, prefs.Default().Language)
	}

	entries, err := os.ReadDir(prefs.BackupDirectoryFor(app.Data))
	if err != nil {
		t.Fatalf("ReadDir backup dir: %v", err)
	}
	foundCorruptBackup := false
	for _, entry := range entries {
		if entry.IsDir() {
			continue
		}
		raw, readErr := os.ReadFile(filepath.Join(prefs.BackupDirectoryFor(app.Data), entry.Name()))
		if readErr == nil && string(raw) == string(corruptRaw) {
			foundCorruptBackup = true
			break
		}
	}
	if !foundCorruptBackup {
		t.Fatalf("expected corrupt preferences.json raw bytes to be backed up under %s", prefs.BackupDirectoryFor(app.Data))
	}

	foundReload := false
	for _, c := range cmds {
		if c == "reloadSettings" {
			foundReload = true
			break
		}
	}
	if !foundReload {
		t.Fatalf("expected reloadSettings command after factory reset, got %v", cmds)
	}

	// Verify ApplyPacket immediately accepts default "auto" language without pendingLang interception.
	app.ApplyPacket(map[string]any{
		"settings": map[string]any{"Language": i18n.LangAuto},
	}, true, "")
	if app.Prefs.Language != i18n.LangAuto {
		t.Fatalf("expected ApplyPacket to accept auto language after reset, got %q", app.Prefs.Language)
	}
}
