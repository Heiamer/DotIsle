package prefs

import (
	"encoding/json"
	"os"
	"path/filepath"
	"testing"
)

func TestAiSessionMonitorSettingsRoundTripAndClamp(t *testing.T) {
	def := DefaultAiSessionMonitor()
	if !def.Enabled || !def.ClaudeCode || !def.Codex || !def.GeminiCli {
		t.Fatalf("unexpected defaults: %+v", def)
	}
	if def.AutoHideCompletedSeconds != 300 {
		t.Fatalf("AutoHideCompletedSeconds = %d, want 300", def.AutoHideCompletedSeconds)
	}

	raw := map[string]any{
		"enabled":                  false,
		"watchPath":                "  C:/tmp/sessions  ",
		"watchDirectoryEnabled":    true,
		"claudeCode":               true,
		"codex":                    false,
		"geminiCli":                true,
		"notifyAwaitingApproval":   false,
		"notifyCompleted":          true,
		"notifyFailed":             false,
		"autoHideCompletedSeconds": 9999,
	}
	parsed := ParseAiSessionMonitor(raw)
	if parsed.Enabled != false || parsed.WatchPath != "C:/tmp/sessions" || !parsed.WatchDirectoryEnabled || parsed.Codex {
		t.Fatalf("unexpected parsed AI settings: %+v", parsed)
	}
	if parsed.AutoHideCompletedSeconds != 3600 {
		t.Fatalf("AutoHideCompletedSeconds clamped = %d, want 3600", parsed.AutoHideCompletedSeconds)
	}

	m := parsed.ToMap()
	for _, key := range []string{
		"enabled", "watchPath", "watchDirectoryEnabled",
		"claudeCode", "codex", "geminiCli",
		"notifyAwaitingApproval", "notifyCompleted", "notifyFailed",
		"autoHideCompletedSeconds",
	} {
		if _, ok := m[key]; !ok {
			t.Errorf("ToMap() missing key %q", key)
		}
	}
}

func TestImAggregatorSettingsSixSourcesAndClamp(t *testing.T) {
	def := DefaultImAggregator()
	if !def.Enabled || !def.Wechat || !def.QQ || !def.Discord || !def.Telegram || !def.DingTalkEnabled || !def.FeishuEnabled {
		t.Fatalf("expected all 6 IM sources enabled by default: %+v", def)
	}
	if def.PrivacyMode || !def.UiaBodyCapture || def.MergeWindowSeconds != 8 {
		t.Fatalf("unexpected IM defaults: %+v", def)
	}

	parsed := ParseImAggregator(map[string]any{
		"enabled":            true,
		"wechat":             true,
		"qq":                 false,
		"dingTalkEnabled":    true,
		"feishuEnabled":      false,
		"discord":            true,
		"telegram":           false,
		"mergeWindowSeconds": -5,
		"privacyMode":        true,
		"uiaBodyCapture":     true,
	})
	if parsed.MergeWindowSeconds != 0 {
		t.Fatalf("MergeWindowSeconds = %d, want min clamp 0", parsed.MergeWindowSeconds)
	}
	if !parsed.PrivacyMode || !parsed.UiaBodyCapture || !parsed.DingTalkEnabled || parsed.FeishuEnabled {
		t.Fatalf("unexpected parsed IM settings: %+v", parsed)
	}

	m := parsed.ToMap()
	if m["dingTalkEnabled"] != true || m["feishuEnabled"] != false || m["uiaBodyCapture"] != true || m["privacyMode"] != true {
		t.Fatalf("ToMap() mismatch: %#v", m)
	}
}

func TestCalendarSyncSettingsAndURLValidation(t *testing.T) {
	cases := []struct {
		srcType string
		url     string
		want    bool
	}{
		{"IcsUrl", "https://calendar.example.com/feed.ics", true},
		{"IcsUrl", "http://127.0.0.1:8080/cal.ics", true},
		{"IcsUrl", "webcal://calendar.example.com/feed.ics", true},
		{"IcsUrl", "file:///etc/passwd", false},
		{"IcsUrl", "javascript:alert(1)", false},
		{"CalDav", "https://caldav.example.com/dav/", true},
		{"CalDav", "ftp://example.com/dav", false},
		{"LocalIcsFile", `C:\Users\Alice\schedule.ics`, true},
		{"LocalIcsFile", `C:\Users\..\evil.ics`, false},
		{"LocalIcsFile", "", false},
	}
	for _, tc := range cases {
		if got := ValidateCalendarSourceURL(tc.srcType, tc.url); got != tc.want {
			t.Errorf("ValidateCalendarSourceURL(%q, %q) = %v, want %v", tc.srcType, tc.url, got, tc.want)
		}
	}

	parsed := ParseCalendarSync(map[string]any{
		"enabled":             true,
		"reminderLeadMinutes": 999,
		"syncIntervalMinutes": 2,
		"todayOnly":           false,
		"showTodos":           true,
		"oneClickJoinEnabled": false,
		"sources": []any{
			map[string]any{
				"id":                     "work-1",
				"name":                   "Work",
				"type":                   "caldav",
				"url":                    "https://caldav.example.com/work/",
				"enabled":                true,
				"colorHex":               "#123456",
				"refreshIntervalMinutes": 1,
				"username":               "alice",
				"credentialRef":          "wincred:dotisle-cal-work",
			},
		},
	})
	if parsed.ReminderLeadMinutes != 120 || parsed.SyncIntervalMinutes != 5 {
		t.Fatalf("clamped calendar timings = (%d, %d), want (120, 5)", parsed.ReminderLeadMinutes, parsed.SyncIntervalMinutes)
	}
	if len(parsed.Sources) != 1 || parsed.Sources[0].RefreshIntervalMinutes != 5 || parsed.Sources[0].CredentialRef != "wincred:dotisle-cal-work" {
		t.Fatalf("unexpected parsed calendar sources: %+v", parsed.Sources)
	}
}

func TestMultiMonitorAndLocalPluginDiscovery(t *testing.T) {
	mm := ParseMultiMonitor(map[string]any{
		"mode": "IndependentPerMonitor",
		"monitors": []any{
			map[string]any{
				"monitorId":  "DISPLAY2",
				"enabled":    true,
				"anchor":     "TopRight",
				"offsetX":    9999,
				"offsetY":    -9999,
				"visibility": "ExpandedOnly",
				"syncMode":   "Independent",
			},
		},
	})
	if mm.Mode != "IndependentPerMonitor" || len(mm.Monitors) != 1 {
		t.Fatalf("unexpected multiMonitor: %+v", mm)
	}
	if mm.Monitors[0].OffsetX != 2000 || mm.Monitors[0].OffsetY != -2000 {
		t.Fatalf("clamped offsets = (%d, %d), want (2000, -2000)", mm.Monitors[0].OffsetX, mm.Monitors[0].OffsetY)
	}

	dir := t.TempDir()
	goodDir := filepath.Join(dir, "plugins", "weather-card")
	if err := os.MkdirAll(goodDir, 0o755); err != nil {
		t.Fatal(err)
	}
	manifest := map[string]any{
		"id":             "weather-card",
		"name":           "Weather Card",
		"version":        "1.2.0",
		"description":    "Local forecast card",
		"cardType":       "metric",
		"defaultEnabled": true,
	}
	raw, _ := json.Marshal(manifest)
	if err := os.WriteFile(filepath.Join(goodDir, "manifest.json"), raw, 0o644); err != nil {
		t.Fatal(err)
	}
	// Invalid manifest should be skipped without failing discovery.
	badDir := filepath.Join(dir, "plugins", "broken-plugin")
	if err := os.MkdirAll(badDir, 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(badDir, "manifest.json"), []byte("{not-json"), 0o644); err != nil {
		t.Fatal(err)
	}

	ps := ParsePluginCardSettings(map[string]any{
		"enabledOverrides": map[string]any{"weather-card": false},
	})
	found := DiscoverLocalPlugins(dir, ps)
	if len(found) != 2 {
		t.Fatalf("DiscoverLocalPlugins = %+v, want 2 entries (weather-card + broken-plugin error)", found)
	}
	var sawGood, sawBad bool
	for _, p := range found {
		if p.ID == "weather-card" && p.Enabled == false && p.Error == "" {
			sawGood = true
		}
		if p.ID == "broken-plugin" && p.Enabled == false && p.Error != "" {
			sawBad = true
		}
	}
	if !sawGood || !sawBad {
		t.Fatalf("unexpected DiscoverLocalPlugins results: %+v", found)
	}
	if isSafePluginDirName("../escape") || isSafePluginDirName("a/b") || !isSafePluginDirName("weather-card") {
		t.Fatalf("unexpected isSafePluginDirName behavior")
	}
}

func TestFileShelfAndWidgetMaterialNormalization(t *testing.T) {
	fs := ParseFileShelf(map[string]any{
		"enabled":           true,
		"transferMode":      "InvalidMode",
		"maxItems":          500,
		"autoExpireMinutes": -5,
		"showPreviewBadge":  false,
	})
	if fs.TransferMode != "copy" || fs.MaxItems != 100 || fs.AutoExpireMinutes != 0 || fs.ShowPreviewBadge {
		t.Fatalf("unexpected FileShelf: %+v", fs)
	}

	cases := []struct {
		key  string
		dark bool
		want string
	}{
		{"solidDark", false, "solidDark"},
		{"solidLight", true, "solidLight"},
		{"couiLight", true, "couiLight"},
		{"couiDark", false, "couiDark"},
		{"m3eLight", true, "couiLight"},
		{"m3eDark", false, "couiDark"},
		{"lumen", true, "solidDark"},
		{"lumen", false, "solidLight"},
		{"", false, "solidLight"},
	}
	for _, tc := range cases {
		if got := NormalizeWidgetMaterial(tc.key, tc.dark); got != tc.want {
			t.Errorf("NormalizeWidgetMaterial(%q, dark=%v) = %q, want %q", tc.key, tc.dark, got, tc.want)
		}
	}
}
