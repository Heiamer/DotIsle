package ui

import (
	"encoding/json"
	"os"
	"path/filepath"
	"testing"
	"unicode"
)

func TestCalendarSourceURLValidation(t *testing.T) {
	valid := []string{
		"https://calendar.google.com/calendar/ical/team/basic.ics",
		"https://caldav.icloud.com:443/12345/calendars/home/",
		"https://93.184.216.34/feed.ics",
		"https://[2606:2800:220:1:248:1893:25c8:1946]/feed.ics",
	}
	for _, u := range valid {
		if err := validateCalendarSourceURL(u); err != nil {
			t.Fatalf("expected valid URL %q, got error: %v", u, err)
		}
	}

	invalid := []string{
		"",
		"http://calendar.google.com/basic.ics",
		"file:///C:/Windows/win.ini",
		"ftp://example.com/cal.ics",
		"https://user:pass@calendar.example.com/basic.ics",
		"https://localhost/cal.ics",
		"https://sub.localhost/cal.ics",
		"https://printer.local/cal.ics",
		"https://metadata.internal/cal.ics",
		"https://intranet/cal.ics",
		"https://127.0.0.1/cal.ics",
		"https://10.0.0.5/cal.ics",
		"https://172.16.0.1/cal.ics",
		"https://192.168.1.10/cal.ics",
		"https://169.254.169.254/latest/meta-data/",
		"https://100.64.0.1/cal.ics",
		"https://[::1]/cal.ics",
		"https://[fe80::1]/cal.ics",
		"https://[fc00::1]/cal.ics",
		"https://[::ffff:127.0.0.1]/cal.ics",
		"https://[64:ff9b::10.0.0.1]/cal.ics",
		"https://calendar.example.com/a .ics",
	}
	for _, u := range invalid {
		if err := validateCalendarSourceURL(u); err == nil {
			t.Fatalf("expected URL %q to be rejected", u)
		}
	}
}

func TestCalendarIPCPayloadsAndMasking(t *testing.T) {
	on := true
	refreshTooLow := 0
	leadTooHigh := 999
	cfg := buildCalendarConfigurePayload(&on, &refreshTooLow, &leadTooHigh)
	if cfg["enabled"] != true || cfg["refreshMinutes"] != 1 || cfg["leadMinutes"] != 180 {
		t.Fatalf("unexpected clamped configure payload: %#v", cfg)
	}

	add := buildCalendarSourceAddPayload("cal-01", "工作日程", "caldav", "https://caldav.example.com/work/", "alice", true)
	if add["id"] != "cal-01" || add["kind"] != "caldav" || add["username"] != "alice" {
		t.Fatalf("unexpected source add payload: %#v", add)
	}
	if _, leaked := add["secret"]; leaked {
		t.Fatalf("secret must never be serialized into IPC settings payload")
	}

	masked := maskCalendarURL("https://calendar.example.com/private-super-secret-token-123456789/basic.ics?key=abc")
	if masked == "https://calendar.example.com/private-super-secret-token-123456789/basic.ics?key=abc" {
		t.Fatalf("expected long secret path/query to be masked, got %q", masked)
	}
}

func TestCalendarStateAndExtensionEnabled(t *testing.T) {
	a := &App{Shell60: true}
	if a.extensionEnabled(PageCalendar60) {
		t.Fatal("calendar extension must be disabled by default when absent")
	}

	a.State = map[string]any{
		"calendarSync": map[string]any{
			"settings": map[string]any{
				"enabled":        true,
				"refreshMinutes": float64(30),
				"leadMinutes":    float64(10),
			},
			"sources": []any{
				map[string]any{"id": "cal-1", "name": "Work", "kind": "ics", "url": "https://cal.example.com/a.ics"},
			},
		},
	}
	if !a.extensionEnabled(PageCalendar60) {
		t.Fatal("calendar extension should be enabled when calendarSync.settings.enabled is true")
	}
	root, settings := a.calendarState60()
	if calendarIntField(settings, "refreshMinutes", 15) != 30 || calendarIntField(settings, "leadMinutes", 15) != 10 {
		t.Fatalf("unexpected calendar settings: %#v", settings)
	}
	if len(calendarMapList(root, "sources")) != 1 {
		t.Fatalf("expected 1 calendar source, got %d", len(calendarMapList(root, "sources")))
	}

	var gotCmd string
	var gotPayload map[string]any
	a.onCommand = func(cmd string, value any) {
		gotCmd = cmd
		gotPayload, _ = value.(map[string]any)
	}
	a.calendarForm = calendarFormState{
		open: true,
		name: "团队日历",
		kind: "ics",
		url:  "http://insecure.example.com/cal.ics",
	}
	a.submitCalendarSourceForm()
	if gotCmd != "" || a.calendarForm.errMsg == "" {
		t.Fatalf("insecure http URL should be rejected before IPC, cmd=%q err=%q", gotCmd, a.calendarForm.errMsg)
	}

	a.calendarForm.url = "https://cal.example.com/team.ics"
	a.submitCalendarSourceForm()
	if gotCmd != "calendarSourceAdd" || gotPayload["name"] != "团队日历" || gotPayload["kind"] != "ics" {
		t.Fatalf("expected calendarSourceAdd IPC command, got cmd=%q payload=%#v", gotCmd, gotPayload)
	}
}

func TestCalendarLocaleFilesParity(t *testing.T) {
	zhPath := filepath.Join("..", "..", "..", "Assets", "Locales", "zh-CN.json")
	enPath := filepath.Join("..", "..", "..", "Assets", "Locales", "en-US.json")

	readLocale := func(p string) map[string]string {
		raw, err := os.ReadFile(p)
		if err != nil {
			t.Fatalf("failed reading locale %s: %v", p, err)
		}
		var out map[string]string
		if err := json.Unmarshal(raw, &out); err != nil {
			t.Fatalf("invalid JSON in %s: %v", p, err)
		}
		return out
	}

	zh := readLocale(zhPath)
	en := readLocale(enPath)
	if len(zh) == 0 || len(zh) != len(en) {
		t.Fatalf("locale key count mismatch: zh=%d en=%d", len(zh), len(en))
	}
	for k, zv := range zh {
		ev, ok := en[k]
		if !ok {
			t.Fatalf("missing key %q in en-US.json", k)
		}
		if zv == "" || ev == "" {
			t.Fatalf("empty translation for key %q", k)
		}
		for _, r := range ev {
			if unicode.Is(unicode.Han, r) {
				t.Fatalf("CJK character %q leaked into en-US.json key %q: %q", r, k, ev)
			}
		}
	}
}
