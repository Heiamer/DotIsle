package ui

import (
	"encoding/json"
	"os"
	"path/filepath"
	"testing"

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

	// Render panel with an awaiting-approval session and click approve + jump buttons.
	app.Connected = true
	app.State["aiSessions"] = []any{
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
