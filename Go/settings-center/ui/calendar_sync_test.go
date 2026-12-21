package ui

import (
	"os"
	"path/filepath"
	"testing"
	"unicode/utf8"

	"github.com/egoist/mygo/ui"
)

func TestCalendarURLValidationAndSSRFGuards(t *testing.T) {
	valid := []string{
		"https://calendar.google.com/calendar/ical/demo/basic.ics",
		"https://caldav.icloud.com/123456/calendars/work/",
		"webcal://p42-caldav.icloud.com/published/2/demo",
		"WEBCALS://feishu.cn/calendar/feed.ics",
		"https://8.8.8.8/feed.ics",
	}
	for _, u := range valid {
		if err := validateCalendarSourceURL(u); err != nil {
			t.Fatalf("expected valid URL %q, got error: %v", u, err)
		}
	}
	if got := normalizeCalendarURL(`  "webcal://cal.example.com/a.ics" `); got != "https://cal.example.com/a.ics" {
		t.Fatalf("normalizeCalendarURL mismatch: %q", got)
	}

	invalid := []string{
		"",
		"http://calendar.example.com/feed.ics",
		"file:///C:/Windows/win.ini",
		"https://user:pass@calendar.example.com/feed.ics",
		"https://localhost/feed.ics",
		"webcal://127.0.0.1/feed.ics",
		"https://127.0.0.1/feed.ics",
		"https://169.254.169.254/latest/meta-data/",
		"https://10.0.0.1/cal.ics",
		"https://198.51.100.2/cal.ics",
		"https://203.0.113.5/cal.ics",
		"https://[2001:db8::1]/cal.ics",
		"https://[2002:7f00:0001::1]/cal.ics",
	}
	for _, u := range invalid {
		if err := validateCalendarSourceURL(u); err == nil {
			t.Fatalf("expected URL %q to be rejected by SSRF guard", u)
		}
	}
}

func TestMaskCalendarURLUtf8Safe(t *testing.T) {
	masked := maskCalendarURL("https://cal.example.com/中文日历路径很长很长/secret-token-12345", "ics")
	if !utf8.ValidString(masked) {
		t.Fatalf("masked URL is invalid UTF-8: %q", masked)
	}
	if masked == "https://cal.example.com/中文日历路径很长很长/secret-token-12345" {
		t.Fatalf("masked URL leaked full secret path: %q", masked)
	}
	localMasked := maskCalendarURL(`C:\Users\dev\Downloads\周会课表.ics`, "file")
	if localMasked != "本地文件 · 周会课表.ics" {
		t.Fatalf("unexpected local file mask: %q", localMasked)
	}
}

func TestDiscoverLocalIcsFilesAndOneClickImport(t *testing.T) {
	dir := t.TempDir()
	icsPath := filepath.Join(dir, "飞书导出日程.ics")
	if err := os.WriteFile(icsPath, []byte("BEGIN:VCALENDAR\r\nEND:VCALENDAR\r\n"), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(dir, "ignore.txt"), []byte("not ics"), 0o600); err != nil {
		t.Fatal(err)
	}

	found := discoverLocalIcsInDirs([]string{dir}, 4)
	if len(found) != 1 || found[0].Name != "飞书导出日程" || found[0].Path != icsPath {
		t.Fatalf("unexpected discovered local ics files: %+v", found)
	}

	a := newTestApp(t)
	a.Connected = true
	var cmds []string
	var addPayload map[string]any
	a.onCommand = func(name string, value any) {
		cmds = append(cmds, name)
		if name == "calendarSourceAdd" {
			addPayload, _ = value.(map[string]any)
		}
	}
	a.importLocalIcsPath(icsPath)
	if len(cmds) != 2 || cmds[0] != "calendarConfigure" || cmds[1] != "calendarSourceAdd" {
		t.Fatalf("expected auto-enable + calendarSourceAdd, got %v", cmds)
	}
	if addPayload["kind"] != "file" || addPayload["url"] != icsPath || addPayload["name"] != "飞书导出日程" {
		t.Fatalf("unexpected local ics payload: %+v", addPayload)
	}
}

func TestCalendarPageCOUI17HeaderAndFormSubmit(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Connected = true
	a.Data = t.TempDir()
	a.Page = PageCalendar60
	a.calendarForm.scanned = true
	a.State["calendarSync"] = map[string]any{
		"settings": map[string]any{
			"enabled":        true,
			"refreshMinutes": float64(15),
			"leadMinutes":    float64(15),
		},
		"sources": []any{
			map[string]any{
				"id":            "cal-work",
				"name":          "工作会议",
				"url":           "https://cal.example.com/work.ics",
				"kind":          "ics",
				"hasCredential": true,
			},
		},
		"upcomingEvents": []any{
			map[string]any{
				"summary":    "架构评审会",
				"timeRange":  "14:00 - 15:00",
				"location":   "会议室 A",
				"countdown":  "10分后",
				"meetingUrl": "https://meet.example.com/room-1",
				"ongoing":    false,
			},
		},
	}

	var gotCmd string
	var gotPayload map[string]any
	a.onCommand = func(name string, value any) {
		gotCmd = name
		gotPayload, _ = value.(map[string]any)
	}

	tkn := theme60(&a.Palette)
	tt := ui.NewTester(func(c *ui.Context) {
		a.calendarHeader60(c, &tkn, 960, 14)
		a.calendar60Page(c, 16, 64, 940)
	}, 980, 960)
	tt.Frame()

	for _, want := range []string{"日历同步与灵动岛日程倒计时", "一站式从其他应用导入日历", "本地 .ics 文件", "Apple iCloud", "飞书日历", "工作会议", "架构评审会", "入会"} {
		if !tt.HasText(want) {
			t.Fatalf("missing expected calendar workbench text %q: %v", want, tt.Texts())
		}
	}

	// 点击顶栏「订阅链接」展开表单，用 webcal:// 提交验证自动规范化为 https://
	if err := tt.Click("订阅链接"); err != nil {
		t.Fatalf("failed to click subscription button: %v", err)
	}
	tt.Frame()
	a.calendarForm.name = "研发周会"
	a.calendarForm.rawURL = "webcal://cal.example.com/dev.ics"
	a.submitCalendarSourceForm()

	if gotCmd != "calendarSourceAdd" || gotPayload["name"] != "研发周会" || gotPayload["url"] != "https://cal.example.com/dev.ics" {
		t.Fatalf("unexpected calendarSourceAdd dispatch: cmd=%q payload=%+v", gotCmd, gotPayload)
	}
}
