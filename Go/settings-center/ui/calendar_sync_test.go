package ui

import (
	"fmt"
	"math/rand"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"time"
	"unicode"
	"unicode/utf16"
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
	tt := ui.NewTester(func() {
		a.calendarHeader60(&tkn, 960, 14)
		a.calendar60Page(16, 64, 940)
	}, 980, 960)
	tt.Frame()

	for _, want := range []string{"接下来 24 小时", "我的日历", "同步日历", "工作会议", "架构评审会", "入会", "添加日历"} {
		if !tt.HasText(want) {
			t.Fatalf("missing expected calendar workbench text %q: %v", want, tt.Texts())
		}
	}

	// 添加日历 → 选择来源 → 填写，webcal:// 自动规范化为 https://
	view := ui.NewTester(a.viewDynamic(func() {
		a.calendarHeader60(&tkn, 960, 14)
		a.calendar60Page(16, 64, 940)
	}), 980, 960)
	view.Frame()
	for _, label := range []string{"添加日历", "导入 飞书日历"} {
		if err := view.Click(label); err != nil {
			t.Fatal(err)
		}
		view.Frame()
	}
	if !a.calendarForm.open || !view.HasText("填写日历信息") {
		t.Fatalf("choosing a source did not open its form: %v", view.Texts())
	}
	a.calendarForm.name = "研发周会"
	a.calendarForm.rawURL = "webcal://cal.example.com/dev.ics"
	a.submitCalendarSourceForm()

	if gotCmd != "calendarSourceAdd" || gotPayload["name"] != "研发周会" || gotPayload["url"] != "https://cal.example.com/dev.ics" {
		t.Fatalf("unexpected calendarSourceAdd dispatch: cmd=%q payload=%+v", gotCmd, gotPayload)
	}
}

func TestEncodeWin32FileFilterWithEmbeddedNUL(t *testing.T) {
	const specFilter = "ICS 文件 (*.ics)\x00*.ics\x00所有文件 (*.*)\x00*.*\x00\x00"
	gotSpec := encodeWin32FileFilter(specFilter)
	wantSpec := utf16.Encode([]rune(specFilter))
	if !slices.Equal(gotSpec, wantSpec) {
		t.Fatalf("encodeWin32FileFilter(spec) mismatch:\n got=%v\nwant=%v", gotSpec, wantSpec)
	}
	if len(gotSpec) < 2 || gotSpec[len(gotSpec)-1] != 0 || gotSpec[len(gotSpec)-2] != 0 {
		t.Fatalf("expected double-NUL terminator, got tail %v", gotSpec[max(0, len(gotSpec)-2):])
	}

	gotActual := encodeWin32FileFilter(calendarIcsFileFilter)
	wantActual := utf16.Encode([]rune(calendarIcsFileFilter))
	if !slices.Equal(gotActual, wantActual) {
		t.Fatalf("encodeWin32FileFilter(calendarIcsFileFilter) mismatch:\n got=%v\nwant=%v", gotActual, wantActual)
	}
	if len(gotActual) < 2 || gotActual[len(gotActual)-1] != 0 || gotActual[len(gotActual)-2] != 0 {
		t.Fatalf("expected double-NUL terminator for calendarIcsFileFilter")
	}

	// 单 NUL 结尾与无 NUL 结尾均应自动补齐为双 0x0000
	singleNul := encodeWin32FileFilter("ICS 文件 (*.ics)\x00*.ics\x00")
	wantSingle := utf16.Encode([]rune("ICS 文件 (*.ics)\x00*.ics\x00\x00"))
	if !slices.Equal(singleNul, wantSingle) {
		t.Fatalf("single-NUL normalization mismatch: got=%v want=%v", singleNul, wantSingle)
	}

	noNul := encodeWin32FileFilter("ICS 文件 (*.ics)\x00*.ics")
	wantNoNul := utf16.Encode([]rune("ICS 文件 (*.ics)\x00*.ics\x00\x00"))
	if !slices.Equal(noNul, wantNoNul) {
		t.Fatalf("no-NUL normalization mismatch: got=%v want=%v", noNul, wantNoNul)
	}

	// 空字符串应返回双 0x0000，确保 &filter[0] 永不越界
	empty := encodeWin32FileFilter("")
	if !slices.Equal(empty, []uint16{0, 0}) {
		t.Fatalf("empty filter mismatch: got=%v want=[0 0]", empty)
	}
}

func TestStartAsyncRecoversPanicAndResetsCounter(t *testing.T) {
	a := newTestApp(t)
	var logMu sync.Mutex
	var logged []string
	a.onAsyncPanicLog = func(summary string) {
		logMu.Lock()
		logged = append(logged, summary)
		logMu.Unlock()
	}

	// nil 任务应安全忽略且不递增计数
	a.startAsync(nil)
	if got := a.asyncRequests.Load(); got != 0 {
		t.Fatalf("expected asyncRequests=0 after nil task, got %d", got)
	}

	started := make(chan struct{})
	a.startAsync(func() {
		close(started)
		panic("simulated syscall.StringToUTF16 NUL panic")
	})

	select {
	case <-started:
	case <-time.After(2 * time.Second):
		t.Fatal("timed out waiting for panicking async task to start")
	}

	deadline := time.Now().Add(2 * time.Second)
	for a.asyncRequests.Load() != 0 {
		if time.Now().After(deadline) {
			t.Fatalf("expected asyncRequests to return to 0 after panic recovery, stuck at %d", a.asyncRequests.Load())
		}
		time.Sleep(5 * time.Millisecond)
	}

	logMu.Lock()
	logCount := len(logged)
	logMu.Unlock()
	if logCount != 1 {
		t.Fatalf("expected 1 injected panic log entry, got %d", logCount)
	}

	// 捕获 panic 后后续正常后台任务仍应正常工作
	done := make(chan struct{})
	a.startAsync(func() {
		close(done)
	})
	select {
	case <-done:
	case <-time.After(2 * time.Second):
		t.Fatal("timed out waiting for follow-up async task")
	}
	deadline = time.Now().Add(2 * time.Second)
	for a.asyncRequests.Load() != 0 {
		if time.Now().After(deadline) {
			t.Fatalf("expected asyncRequests to return to 0 after normal task, stuck at %d", a.asyncRequests.Load())
		}
		time.Sleep(5 * time.Millisecond)
	}
}

func TestStartAsyncPanicResetsCallerBusyState(t *testing.T) {
	a := newTestApp(t)
	var uiMu sync.Mutex
	a.onApplyAsync = func(fn func()) {
		uiMu.Lock()
		defer uiMu.Unlock()
		fn()
	}
	a.onAsyncPanicLog = func(string) {}

	waitZero := func(label string) {
		t.Helper()
		deadline := time.Now().Add(2 * time.Second)
		for a.asyncRequests.Load() != 0 {
			if time.Now().After(deadline) {
				t.Fatalf("%s: expected asyncRequests=0 after panic, stuck at %d", label, a.asyncRequests.Load())
			}
			time.Sleep(5 * time.Millisecond)
		}
	}

	// 1. 模拟日历源表单 busy=true 时后台任务 panic，验证 onPanic 经 applyAsync 复位 busy 并提示错误
	f := &a.calendarForm
	f.busy = true
	f.errMsg = ""
	a.startAsync(func() {
		panic("simulated calendar save panic")
	}, func(any) {
		f.busy = false
		f.errMsg = "保存日历源时发生内部异常，请重试"
		a.pushToast(f.errMsg)
	})
	waitZero("calendarForm")

	uiMu.Lock()
	calBusy, calErr, calToast := f.busy, f.errMsg, a.toast
	uiMu.Unlock()
	if calBusy {
		t.Fatal("expected calendarForm.busy to be reset to false after async panic")
	}
	if calErr == "" || calToast == "" {
		t.Fatalf("expected error message and toast after calendar panic, got err=%q toast=%q", calErr, calToast)
	}

	// 2. 模拟备份面板 busy=true 时后台任务 panic，验证 onPanic 复位 backup.busy 并设置失败状态
	a.backup.busy = true
	a.backup.statusError = false
	a.backup.statusText = ""
	a.startAsync(func() {
		panic("simulated backup IPC panic")
	}, func(any) {
		a.backup.busy = false
		a.backup.statusError = true
		a.backup.statusText = "备份操作发生内部异常，请重试"
		a.backup.statusDetail = ""
		a.pushToast(a.backup.statusText)
	})
	waitZero("backup")

	uiMu.Lock()
	bkBusy, bkErr, bkText := a.backup.busy, a.backup.statusError, a.backup.statusText
	uiMu.Unlock()
	if bkBusy {
		t.Fatal("expected backup.busy to be reset to false after async panic")
	}
	if !bkErr || bkText == "" {
		t.Fatalf("expected backup statusError=true and statusText after panic, got err=%v text=%q", bkErr, bkText)
	}

	// 3. 无自定义 onPanic 时仍应通过 applyAsync 提示用户已自动恢复
	a.toast = ""
	a.startAsync(func() {
		panic("simulated default recovery panic")
	})
	waitZero("default")

	uiMu.Lock()
	defaultToast := a.toast
	uiMu.Unlock()
	if defaultToast == "" {
		t.Fatal("expected fallback toast when async task panics without custom onPanic")
	}
}

func TestAsyncPanicLogSanitizationAndRotation(t *testing.T) {
	rawPanic := `request failed for https://alice:s3cr3t@cal.example.com/feed.ics Bearer eyJhbGciOiJIUzI1NiJ9 token=super_secret_123 password:hunter2 key=sk-1234567890abcdef path=C:\Users\alice\Desktop\private.ics unix=/home/alice/.config/secret` + "\nforged-line"
	rawStack := []byte("goroutine 7 [running]:\n\tC:/Users/alice/DotIsle/Go/settings-center/ui/root.go:428 +0x10\n\t/home/alice/work/file.go:12 +0x20\n")

	summary := formatAsyncPanicSummary(rawPanic, rawStack)
	for _, leaked := range []string{"s3cr3t", "eyJhbGciOiJIUzI1NiJ9", "super_secret_123", "hunter2", "sk-1234567890abcdef", `C:\Users\alice\Desktop\private.ics`, "/home/alice/.config/secret", "Users/alice", "/home/alice"} {
		if strings.Contains(summary, leaked) {
			t.Fatalf("expected sensitive token/path %q to be redacted in summary:\n%s", leaked, summary)
		}
	}
	if !strings.Contains(summary, "[REDACTED]") || !strings.Contains(summary, "[REDACTED_PATH]") || !strings.Contains(summary, "<HOME>") {
		t.Fatalf("expected redaction markers in summary:\n%s", summary)
	}

	// 对抗用例：JSON 引号键值、转义/嵌套 JSON、下划线键名、带引号赋值、Authorization Basic/Bearer、多段 Set-Cookie/Cookie、自定义认证头、独立 JWT、path: 前缀路径
	adversarialCases := []struct {
		name   string
		input  string
		leaked []string
		marker string
	}{
		{
			name:   "json_quoted_kv",
			input:  `{"token":"super_secret_json","client_secret": "json_client_secret_42"}`,
			leaked: []string{"super_secret_json", "json_client_secret_42"},
			marker: "[REDACTED]",
		},
		{
			name:   "escaped_and_nested_json",
			input:  fmt.Sprintf("%q", `{"token":"escaped_tok_1","X_API_KEY":"escaped_key_2","Cookie":"sid=s1; auth=s2; csrf=s3"}`) + ` {"payload":"{\"token\":\"nested_tok_99\",\"password\":\"nested_pwd_88\"}"}`,
			leaked: []string{"escaped_tok_1", "escaped_key_2", "sid=s1", "auth=s2", "csrf=s3", "nested_tok_99", "nested_pwd_88"},
			marker: "[REDACTED]",
		},
		{
			name:   "underscore_env_keys",
			input:  `X_API_KEY=underscore_secret_k1 MY_SECRET_TOKEN=underscore_tok_k2 DB_PASSWORD=underscore_pwd_k3 AUTH_HEADER=underscore_auth_k4`,
			leaked: []string{"underscore_secret_k1", "underscore_tok_k2", "underscore_pwd_k3", "underscore_auth_k4"},
			marker: "[REDACTED]",
		},
		{
			name:   "quoted_assignments",
			input:  `config password="hunter2_quoted" 'secret': 'single_quoted_val'`,
			leaked: []string{"hunter2_quoted", "single_quoted_val"},
			marker: "[REDACTED]",
		},
		{
			name:   "authorization_basic_and_json",
			input:  `Authorization: Basic dXNlcjpwYXNz "Authorization": "Bearer abcdef1234567890"`,
			leaked: []string{"dXNlcjpwYXNz", "abcdef1234567890"},
			marker: "[REDACTED]",
		},
		{
			name:   "multi_segment_cookie_and_set_cookie",
			input:  `Cookie: sid=first-secret-A1; auth=second-secret-B2; csrf=third-secret-C3; extra=fourth-secret-D4` + "\n" + `Set-Cookie: session=cookie_secret_val; Expires=Wed, 21 Oct 2026 07:28:00 GMT; Path=/; HttpOnly` + "\n" + `X-Request-Id: req-visible-1`,
			leaked: []string{"first-secret-A1", "second-secret-B2", "third-secret-C3", "fourth-secret-D4", "cookie_secret_val"},
			marker: "[REDACTED]",
		},
		{
			name:   "inline_set_cookie_and_cookie",
			input:  `Set-Cookie: session=cookie_secret_val; Path=/; HttpOnly Cookie: sid=my_sid_999; pref=dark; csrf=third-secret-C3`,
			leaked: []string{"cookie_secret_val", "my_sid_999", "pref=dark", "third-secret-C3"},
			marker: "[REDACTED]",
		},
		{
			name:   "custom_headers_and_jwt",
			input:  `X-API-Key: custom_api_key_xyz X-Auth-Token=custom_auth_tok_789 jwt=eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0NTY3ODkwIn0.SflKxwRJSMeKKF2QT4fwpMeJf36POk6yJV_adQssw5c`,
			leaked: []string{"custom_api_key_xyz", "custom_auth_tok_789", "SflKxwRJSMeKKF2QT4fwpMeJf36POk6yJV_adQssw5c"},
			marker: "[REDACTED]",
		},
		{
			name:   "colon_prefixed_local_paths",
			input:  `open failed path:C:\Users\alice\secret.ics unix_path:/home/alice/private.ics`,
			leaked: []string{`C:\Users\alice\secret.ics`, "/home/alice/private.ics", "alice"},
			marker: "[REDACTED_PATH]",
		},
		{
			name:   "unquoted_password_with_punctuation",
			input:  `auth failed password=secQ6_first,defsecret-Q6;tailQ6\partQ6}moreQ6`,
			leaked: []string{"secQ6_first", "defsecret-Q6", "tailQ6", "partQ6", "moreQ6"},
			marker: "[REDACTED]",
		},
		{
			name:   "escaped_json_with_escaped_quotes_in_password",
			input:  `{\"password\":\"hunterF4_part1\\\"hunterF4_part2\",\"secretValue\":\"secretZ9_part1\\\"secretZ9_part2\"}`,
			leaked: []string{"hunterF4_part1", "hunterF4_part2", "secretZ9_part1", "secretZ9_part2"},
			marker: "[REDACTED]",
		},
		{
			name:   "paths_with_spaces_unquoted_and_quoted",
			input:  `path:C:\Users\alice\My Secret\private-U1.ics unix_path:/home/alice/My Secret/calendar data/private-U2.ics quoted="C:\Users\bob\My Folder\secret-U3.ics" unc="\\fileserver\My Share\Secret Folder\cal-U4.ics"`,
			leaked: []string{"alice", "My Secret", "private-U1.ics", "calendar data", "private-U2.ics", "bob", "My Folder", "secret-U3.ics", "fileserver", "My Share", "Secret Folder", "cal-U4.ics"},
			marker: "[REDACTED_PATH]",
		},
		{
			name:   "camelcase_sensitive_keys",
			input:  `secretValue=camel_secret_1 passwordHash=camel_hash_2 apiKeyExpires=2026-12-31T00:00:00Z tokenValue="camel_tok_3" authHeader=camel_auth_4`,
			leaked: []string{"camel_secret_1", "camel_hash_2", "2026-12-31T00:00:00Z", "camel_tok_3", "camel_auth_4"},
			marker: "[REDACTED]",
		},
		{
			name:   "redacted_prefix_bypass_kv_and_header",
			input:  `password=[REDACTED]leak-KV1,user=bob Authorization: [REDACTED]tok-H1 password=[REDACTED]disk-leak-R1`,
			leaked: []string{"leak-KV1", "tok-H1", "disk-leak-R1"},
			marker: "[REDACTED]",
		},
		{
			name:   "unquoted_closers_and_cookie_brace",
			input:  "password=secKV4_a} tail-KV4\npassword=secKV4_b}tail-KV4b\npassword=secKV5_d] tail-KV5\npassword=secKV6_g) tail-KV6\npassword=abc} disk-brace-tail-R11\nCookie: sid=secH3_sid} tail-H3; theme=darkH3",
			leaked: []string{"secKV4_a", "tail-KV4", "secKV4_b", "tail-KV4b", "secKV5_d", "tail-KV5", "secKV6_g", "tail-KV6", "disk-brace-tail-R11", "secH3_sid", "tail-H3", "theme=darkH3"},
			marker: "[REDACTED]",
		},
		{
			name:   "unquoted_kv_spaces_and_marker_space",
			input:  "password=abc def-R11\npassphrase=correct horse battery staple-R11\nsecret=firstpart secondsecret-R11\npassword=correct horse-battery-disk-R11\npassword=[REDACTED] leak-R11\npassword=[REDACTED]\tleak-tab-R11\npassword=[REDACTED]\nleak-nl-R11\npassword=[REDACTED] disk-marker-space-R11\npassword=\"quoted-sec-1\"attached-tail-Q1\npassword=\"quoted-sec-2\" plain-tail-Q2\nrecovery_key=alpha beta gamma-disk-R12",
			leaked: []string{"abc", "def-R11", "correct", "horse", "battery", "staple-R11", "firstpart", "secondsecret-R11", "horse-battery-disk-R11", "leak-R11", "leak-tab-R11", "leak-nl-R11", "disk-marker-space-R11", "quoted-sec-1", "attached-tail-Q1", "quoted-sec-2", "plain-tail-Q2", "alpha", "beta", "gamma-disk-R12"},
			marker: "[REDACTED]",
		},
		{
			name:   "header_not_terminated_by_lowercase_word_colon",
			input:  "Authorization: Custom firstword other:disk-auth-tail-R11 trailing-visible\nAuthorization: Bearer tok-auth-R11 other:disk-auth-tail-R11b\nAuthorization: Bearer tok-auth-R12 other: disk-auth-space-R12\nCookie: sid=abc other:disk-cookie-tail-R11\nCookie: sid=ck-R12; foo: disk-cookie-space-R12",
			leaked: []string{"firstword", "disk-auth-tail-R11", "trailing-visible", "tok-auth-R11", "disk-auth-tail-R11b", "tok-auth-R12", "disk-auth-space-R12", "sid=abc", "disk-cookie-tail-R11", "ck-R12", "disk-cookie-space-R12"},
			marker: "[REDACTED]",
		},
		{
			name:   "bare_unicode_long_s_auth_schemes",
			input:  "Ba\u017fic disk-bare-longs-basic-R11\nDige\u017ft username=\"bare-uni-u\", response=\"disk-bare-longs-digest-R11\"\nToken cred_tok_12345",
			leaked: []string{"disk-bare-longs-basic-R11", "bare-uni-u", "disk-bare-longs-digest-R11", "cred_tok_12345"},
			marker: "[REDACTED]",
		},
		{
			name:   "paths_hard_boundary_no_tail_leak_and_extra_roots",
			input:  "open /home/aliceR11/archive.old 1/3\nopen /home/aliceR11b/archive.old N/A\nopen C:/Users/aliceR11c/archive.old 1/3\nopen C:/Users/aliceR11d/archive.old N/A\nopen /home/aliceR11e/calendar.ics for read/write done\nopen C:/Users/aliceR11f/calendar.ics for read/write done\nopen C:\\Users\\aliceR11g\\calendar.ics for read/write done\nopen 'C:\\Users\\aliceR11h\\Bob')s Folder\\secret-R11h.ics'\n路径C:\\Users\\aliceR11i\\non-ascii-prefix.ics\nopen \\Users\\aliceR11j\\root-rel.ics\nopen /workspace/projR11k/secret.ics /data/storeR11l/secret.ics /Applications/AppR11m/secret.ics",
			leaked: []string{"aliceR11", "archive.old", "1/3", "aliceR11b", "N/A", "aliceR11c", "aliceR11d", "aliceR11e", "read/write", "aliceR11f", "aliceR11g", "aliceR11h", "secret-R11h.ics", "aliceR11i", "non-ascii-prefix.ics", "aliceR11j", "root-rel.ics", "projR11k", "storeR11l", "AppR11m"},
			marker: "[REDACTED_PATH]",
		},
		{
			name:   "folded_cookie_continuation",
			input:  "Cookie: sid=secFold_H5;\r\n pref=folded-H6\r\n\tauth=folded-H7\r\n\tsid2:folded-colon-H8\r\nX-Request-Id: req-visible-fold",
			leaked: []string{"secFold_H5", "pref=folded-H6", "auth=folded-H7", "folded-colon-H8"},
			marker: "[REDACTED]",
		},
		{
			name:   "paths_with_legal_punctuation",
			input:  "open C:\\Users\\aliceP1\\Bob's FolderP1\\private-P1.ics\nopen /home/aliceP2/Bob's FolderP2/private-P2.ics\nopen C:\\Users\\aliceP4\\{GUID-P4} PrivateP4\\private-P4.ics\nopen C:\\Users\\aliceP6\\(finalP6) private-P6.ics\nopen C:\\Users\\aliceP7\\Rock' n Roll\\disk-rock-unquoted-P7.ics",
			leaked: []string{"aliceP1", "FolderP1", "private-P1.ics", "aliceP2", "FolderP2", "private-P2.ics", "aliceP4", "GUID-P4", "PrivateP4", "private-P4.ics", "aliceP6", "finalP6", "private-P6.ics", "aliceP7", "Roll", "disk-rock-unquoted-P7.ics"},
			marker: "[REDACTED_PATH]",
		},
		{
			name:   "quoted_space_indexed_and_dotted_keys",
			input:  `"password hash"=hash_secret_1 password[0]=idx_secret_2 secret.value=dot_secret_3`,
			leaked: []string{"hash_secret_1", "idx_secret_2", "dot_secret_3"},
			marker: "[REDACTED]",
		},
		{
			name:   "redacted_path_prefix_bypass",
			input:  `[REDACTED_PATH]C:\Users\alice\secret-P9.ics [REDACTED_PATH]/Users/alice/secret-P10.ics [REDACTED_PATH]/secret-P11.ics [REDACTED_PATH]\secret-P12.ics`,
			leaked: []string{"alice", "secret-P9.ics", "secret-P10.ics", "secret-P11.ics", "secret-P12.ics"},
			marker: "[REDACTED_PATH]",
		},
		{
			name:   "authorization_unknown_and_param_schemes",
			input:  "Authorization: Custom supersecret-private-R5\nAuthorization: Custom+V1 supersecret-plus-R5p\nAuthorization: VeryLongCustomAuthSchemeNameExceeding32Bytes12345 supersecret-long-R5l\nAuthorization: DPoP dpop-opaque-secret-R6\nAuthorization: SSWS ssws-secret-token-R7\nAuthorization: Hawk id = \"dh37fgj492je\", ts = \"1353832234\", nonce = \"j4h3g2\", mac = \"hawk-mac-secret-R8\"\nAuthorization: MAC id=\"mac-id-R9\", ts=\"1353832234\", mac=\"mac-secret-R10\"\nAuthorization: Digest username = \"digest-user-R11\" , realm = \"test\", response = \"leak-digest-space-eq-S10\"\nAuthorization: HOBA result=\"hoba-res-R17\", maxs=\"hoba-max-R18\"\nAuthorization: Mutual user=\"mut-user-R19\", response=\"mut-resp-R20\"\nAuthorization: SCRAM-SHA-256 data=\"scram-data-R21\", sid=\"scram-sid-R22\"\nAuthorization: AWS4-HMAC-SHA256 Credential=aws4-cred-R23, SignedHeaders=host, Signature=aws4-sig-R24\nAuthorization: Bearer\r\n folded-bearer-R13\r\nX-Request-Id: req-visible-auth",
			leaked: []string{"supersecret-private-R5", "supersecret-plus-R5p", "supersecret-long-R5l", "dpop-opaque-secret-R6", "ssws-secret-token-R7", "dh37fgj492je", "hawk-mac-secret-R8", "mac-id-R9", "mac-secret-R10", "digest-user-R11", "leak-digest-space-eq-S10", "hoba-res-R17", "hoba-max-R18", "mut-user-R19", "mut-resp-R20", "scram-data-R21", "scram-sid-R22", "aws4-cred-R23", "aws4-sig-R24", "folded-bearer-R13"},
			marker: "[REDACTED]",
		},
		{
			name:   "unicode_long_s_auth_schemes",
			input:  "Authorization: Ba\u017fic unicode-basic-secret-U1\nAuthorization: Dige\u017ft username=\"uni-user-U2\", response=\"unicode-digest-secret-U3\"\nProxy-Authorization: Ba\u017fic unicode-proxy-secret-U4\nX-Request-Id: req-visible-unicode",
			leaked: []string{"unicode-basic-secret-U1", "uni-user-U2", "unicode-digest-secret-U3", "unicode-proxy-secret-U4"},
			marker: "[REDACTED]",
		},
		{
			name:   "redacted_space_and_punct_prefix_bypass",
			input:  "Authorization: [REDACTED] disk-auth-space-D1\nCookie: [REDACTED] disk-cookie-space-D2\npassword=[REDACTED],secret-kv-comma-D3 password=[REDACTED];secret-kv-semi-D4 password=[REDACTED]}secret-kv-brace-D5",
			leaked: []string{"disk-auth-space-D1", "disk-cookie-space-D2", "secret-kv-comma-D3", "secret-kv-semi-D4", "secret-kv-brace-D5"},
			marker: "[REDACTED]",
		},
		{
			name:   "cookie_quoted_comma_brace_and_folded_sid2",
			input:  "Cookie: \"sid=quoted-H8\"; theme=mixed-H8; csrf=extra-H9\nCookie: \"sid=quoted-C1\", sid2=comma-secret-C1\nCookie: \"sid=quoted-C2\"}; sid2=brace-secret-C2\nCookie: \"sid=quoted-C3\"\r\n sid2:folded-secret-C3\r\nSet-Cookie: \"session=quoted-S1\"; Path=/; HttpOnly",
			leaked: []string{"quoted-H8", "theme=mixed-H8", "extra-H9", "quoted-C1", "comma-secret-C1", "quoted-C2", "brace-secret-C2", "quoted-C3", "folded-secret-C3", "quoted-S1"},
			marker: "[REDACTED]",
		},
		{
			name:   "paths_single_quoted_apostrophe_dots_brackets_and_unix_roots",
			input:  "open 'C:\\Users\\aliceR5\\Bob's FolderR5\\q-R5.ics'\nopen 'C:\\Users\\aliceR5r\\Rock' n Roll\\disk-rock-D11.ics'\nopen '/home/aliceR5u/Bob's FolderR5u/q-R5u.ics'\nopen '/home/aliceR5ru/Rock' n Roll/disk-rock-D12.ics'\nopen C:\\Users\\aliceR5w\\archive.old private folderW\\s-R5w.ics\nopen /home/aliceR5x/archive.old private folderX/s-R5x.ics\nopen /opt/dotisleR6/archive.old private folderO/s-R6.ics\nopen /var/dotisleVar/s-R6v.ics /etc/dotisleEtc/s-R6e.ics /tmp/dotisleTmp/s-R6t.ics /srv/dotisleSrv/s-R6s.ics /mnt/dotisleMnt/s-R6m.ics /private/dotislePriv/s-R6p.ics\nopen [C:\\Users\\aliceR7\\bracket-secret-R7.ics] (C:\\Users\\aliceR8\\paren-secret-R8.ics) {/opt/dotisleR9/brace-secret-R9.ics}",
			leaked: []string{"aliceR5", "FolderR5", "q-R5.ics", "aliceR5r", "disk-rock-D11.ics", "aliceR5u", "FolderR5u", "q-R5u.ics", "aliceR5ru", "disk-rock-D12.ics", "aliceR5w", "folderW", "s-R5w.ics", "aliceR5x", "folderX", "s-R5x.ics", "dotisleR6", "folderO", "s-R6.ics", "dotisleVar", "s-R6v.ics", "dotisleEtc", "s-R6e.ics", "dotisleTmp", "s-R6t.ics", "dotisleSrv", "s-R6s.ics", "dotisleMnt", "s-R6m.ics", "dotislePriv", "s-R6p.ics", "aliceR7", "bracket-secret-R7.ics", "aliceR8", "paren-secret-R8.ics", "dotisleR9", "brace-secret-R9.ics"},
			marker: "[REDACTED_PATH]",
		},
		{
			name:   "authorization_opaque_after_param_scheme",
			input:  "Authorization: Hawk opaque-hawk-R14\nAuthorization: MAC opaque-mac-R15\nAuthorization: Digest opaque-digest-R16",
			leaked: []string{"opaque-hawk-R14", "opaque-mac-R15", "opaque-digest-R16"},
			marker: "[REDACTED]",
		},
		{
			name:   "cookie_quoted_with_attached_tail",
			input:  `Cookie: "sid=quoted-H10"extra-H11; theme=mixed-H12`,
			leaked: []string{"quoted-H10", "extra-H11", "theme=mixed-H12"},
			marker: "[REDACTED]",
		},
		{
			name:   "lowercase_compound_leading_underscore_and_apostrophe_kv",
			input:  `clientsecret=lc_sec_1 accesstoken=lc_tok_2 refreshtoken=lc_ref_3 privatekey=lc_pk_4 apikeys=pl_api_1 accesstokens=pl_acc_2 refreshtokens=pl_ref_3 clientsecrets=pl_cs_4 privatekeys=pl_pk_5 2fa_token=twofa_secret_1 2fa_secret=twofa_secret_2 1password=onepass_secret_3 0_auth=zeroauth_secret_4 cred=ext_cred_5 credential=ext_credential_6 passwd=ext_passwd_7 pwd=ext_pwd_8 signature=ext_sig_9 hmac=ext_hmac_10 csrf=ext_csrf_11 xsrf=ext_xsrf_12 session_id=ext_sid_13 _password=lead_under_K1 __token=lead_under_K2 _api_key=lead_under_K3 password='it's-leak-K3'`,
			leaked: []string{"lc_sec_1", "lc_tok_2", "lc_ref_3", "lc_pk_4", "pl_api_1", "pl_acc_2", "pl_ref_3", "pl_cs_4", "pl_pk_5", "twofa_secret_1", "twofa_secret_2", "onepass_secret_3", "zeroauth_secret_4", "ext_cred_5", "ext_credential_6", "ext_passwd_7", "ext_pwd_8", "ext_sig_9", "ext_hmac_10", "ext_csrf_11", "ext_xsrf_12", "ext_sid_13", "lead_under_K1", "lead_under_K2", "lead_under_K3", "s-leak-K3"},
			marker: "[REDACTED]",
		},
	}
	for _, tc := range adversarialCases {
		got := sanitizeAsyncPanicValue(tc.input)
		for _, secret := range tc.leaked {
			if strings.Contains(got, secret) {
				t.Fatalf("case %s: expected secret %q to be redacted in %q", tc.name, secret, got)
			}
		}
		if !strings.Contains(got, tc.marker) {
			t.Fatalf("case %s: expected %s marker in %q", tc.name, tc.marker, got)
		}
		if got2 := sanitizeAsyncPanicValue(got); got2 != got {
			t.Fatalf("case %s: expected idempotent sanitization:\n1st: %q\n2nd: %q", tc.name, got, got2)
		}
	}

	// 反误伤与反吞噬回归：普通键名不被误抹，合法后续字段与尾随可见文本不被吞噬
	preserveCases := []struct {
		name     string
		input    string
		mustHave []string
		mustNot  []string
	}{
		{
			name:     "benign_similar_keys_and_diagnostics_not_redacted",
			input:    `runtime error: invalid memory address at ui.submitCalendarSourceForm:142 author=Alice authority=root keyboard=QWERTY monkey=capuchin secretary=Jane authentic=true status=500 retry=3 X-Request-Id: req-123`,
			mustHave: []string{"runtime error: invalid memory address at ui.submitCalendarSourceForm:142", "author=Alice", "authority=root", "keyboard=QWERTY", "monkey=capuchin", "secretary=Jane", "authentic=true", "status=500", "retry=3", "X-Request-Id: req-123"},
			mustNot:  []string{"[REDACTED]"},
		},
		{
			name:     "benign_non_secret_key_names_not_redacted",
			input:    `publicKey=pub-123 public_key=pub-456 sshPublicKey=ssh-pub-789 sortKey=asc cacheKey=k1 keyType=RSA primaryKey=pk-1`,
			mustHave: []string{"publicKey=pub-123", "public_key=pub-456", "sshPublicKey=ssh-pub-789", "sortKey=asc", "cacheKey=k1", "keyType=RSA", "primaryKey=pk-1"},
			mustNot:  []string{"[REDACTED]"},
		},
		{
			name:     "benign_metadata_keys_and_token_prose_not_redacted",
			input:    `authMethod=oauth2 authMode=pkce passwordPolicy=strict signatureAlgorithm=RS256 hmacAlgorithm=SHA256 credStatus=active tokenType=Bearer authEnabled=true passwordLength=16 Token expired Token invalid`,
			mustHave: []string{"authMethod=oauth2", "authMode=pkce", "passwordPolicy=strict", "signatureAlgorithm=RS256", "hmacAlgorithm=SHA256", "credStatus=active", "tokenType=Bearer", "authEnabled=true", "passwordLength=16", "Token expired", "Token invalid"},
			mustNot:  []string{"[REDACTED]"},
		},
		{
			name:     "comma_separated_fields_and_diagnostics_not_swallowed",
			input:    `password=abc,user=alice,role=admin; password=def, status=500; password=ghi} user=bob; password='it's-secret' status=ok`,
			mustHave: []string{"password=[REDACTED],user=alice,role=admin;", "password=[REDACTED], status=500;", "password=[REDACTED]} user=bob;", "password='[REDACTED]' status=ok"},
			mustNot:  []string{"abc", "def", "ghi", "it's-secret"},
		},
		{
			name:     "quoted_empty_kv_and_headers_with_paths_idempotent",
			input:    "password=\"\",/home/alice/a.ics\npassword=\"abc\",[REDACTED_PATH]\n\"Cookie\": \"sid=sec-c1\", C:\\Users\\alice\\a.ics\n\"Authorization\": \"Bearer sec-a1\", C:\\Users\\alice\\b.ics\nCookie: sid=abc C:\\Users\\alice\\a.ics\nAuthorization: Custom firstword C:\\Users\\alice\\a.ics",
			mustHave: []string{`password="[REDACTED]",[REDACTED_PATH]`, `"Cookie": "[REDACTED]", [REDACTED_PATH]`, `"Authorization": "[REDACTED]", [REDACTED_PATH]`, `Cookie: [REDACTED]`, `Authorization: [REDACTED]`},
			mustNot:  []string{"alice", "sec-c1", "sec-a1", "firstword"},
		},
		{
			name:     "prefix_bypass_preserves_next_comma_field",
			input:    `password=[REDACTED]leak-KV1,user=bob`,
			mustHave: []string{"password=[REDACTED],user=bob"},
			mustNot:  []string{"leak-KV1"},
		},
		{
			name:     "path_hard_boundaries_wrappers_and_structured_fields",
			input:    "open [C:\\Users\\alice\\bracket.ics]\nopen </home/alice/angle.ics>\nopen (C:\\Users\\alice\\file (1).ics): N/A\nopen (path=C:\\Users\\alice\\wrapped.ics)\nopen (see /home/alice/wrapped2.ics)\nopen {/opt/dotisle/in-brace.ics}\nopen /home/alice/calendar.ics, user=bob\nopen C:\\Users\\alice\\calendar.ics; status=500\nopen (C:\\Users\\alice\\unbalanced (folder\\a.ics, user=carol",
			mustHave: []string{"open [REDACTED_PATH]", "open <[REDACTED_PATH]>", "open ([REDACTED_PATH]): N/A", "open (path=[REDACTED_PATH])", "open (see [REDACTED_PATH])", "open {[REDACTED_PATH]}", "open [REDACTED_PATH], user=bob", "open [REDACTED_PATH]; status=500", "open ([REDACTED_PATH], user=carol"},
			mustNot:  []string{"alice", "bracket.ics", "angle.ics", "file (1).ics", "wrapped.ics", "wrapped2.ics", "in-brace.ics", "calendar.ics", "unbalanced", "[[REDACTED_PATH]]"},
		},
		{
			name:     "authorization_preserves_following_header",
			input:    "Authorization: Basic dXNlcjpwYXNz\r\nX-Request-Id: req-visible-auth-1\nAuthorization: Custom+V1 supersecret-private-R5\r\nX-Request-Id: req-visible-auth-2\nAuthorization: Digest key = \"u1\", response = \"resp-secret\"\r\nX-Request-Id: req-visible-auth-3",
			mustHave: []string{"Authorization: [REDACTED] X-Request-Id: req-visible-auth-1", "Authorization: [REDACTED] X-Request-Id: req-visible-auth-2", "Authorization: [REDACTED] X-Request-Id: req-visible-auth-3"},
			mustNot:  []string{"dXNlcjpwYXNz", "supersecret-private-R5", "resp-secret"},
		},
		{
			name:     "folded_cookie_preserves_following_header",
			input:    "Cookie: sid=abc;\r\n pref=folded-H6\r\n sid2:folded-H7\r\nX-Request-Id: req-visible-9",
			mustHave: []string{"Cookie: [REDACTED] X-Request-Id: req-visible-9"},
			mustNot:  []string{"sid=abc", "pref=folded-H6", "folded-H7"},
		},
		{
			name:     "quoted_cookie_preserves_following_header",
			input:    "Cookie: \"sid=abc\"; theme=mixed-H8\r\nX-Request-Id: req-visible-10",
			mustHave: []string{"Cookie: [REDACTED] X-Request-Id: req-visible-10"},
			mustNot:  []string{"sid=abc", "theme=mixed-H8"},
		},
		{
			name:     "dotted_and_apostrophe_paths_preserve_quoted_boundaries",
			input:    "open 'C:\\Users\\alice\\Bob's Folder\\q-R5.ics' for preview\nopen 'C:\\Users\\alice\\Rock' n Roll\\disk-rock-D11.ics' N/A\nopen 'C:\\Users\\alice\\Bob')s Folder\\q-R6.ics' status=ok",
			mustHave: []string{"open [REDACTED_PATH] for preview", "open [REDACTED_PATH] N/A", "open [REDACTED_PATH] status=ok"},
			mustNot:  []string{"alice", "Bob's", "q-R5.ics", "disk-rock-D11.ics", "q-R6.ics"},
		},
		{
			name:     "multiline_kv_and_header_idempotent_after_collapse",
			input:    "password=secret-NL1\nuser=alice\nCookie: sid=secret-NL2\nX-Request-Id: req-nl-cookie",
			mustHave: []string{"password=[REDACTED] user=alice", "Cookie: [REDACTED] X-Request-Id: req-nl-cookie"},
			mustNot:  []string{"secret-NL1", "secret-NL2"},
		},
		{
			name:     "path_paired_delimiters_preserve_trailing",
			input:    `open (C:\Users\alice\in-paren.ics) after {/opt/dotisle/in-brace.ics} done </home/alice/in-angle.ics> ok`,
			mustHave: []string{"open ([REDACTED_PATH]) after {[REDACTED_PATH]} done <[REDACTED_PATH]> ok"},
			mustNot:  []string{"alice", "in-paren.ics", "in-brace.ics", "in-angle.ics"},
		},
	}
	for _, tc := range preserveCases {
		got := sanitizeAsyncPanicValue(tc.input)
		for _, want := range tc.mustHave {
			if !strings.Contains(got, want) {
				t.Fatalf("preserve case %s: expected %q to remain in %q", tc.name, want, got)
			}
		}
		for _, bad := range tc.mustNot {
			if strings.Contains(got, bad) {
				t.Fatalf("preserve case %s: expected %q not to appear in %q", tc.name, bad, got)
			}
		}
		if got2 := sanitizeAsyncPanicValue(got); got2 != got {
			t.Fatalf("preserve case %s: expected idempotent sanitization:\n1st: %q\n2nd: %q", tc.name, got, got2)
		}
	}

	// 超长输入截断后仍应满足幂等性且不超过 rune 上限
	longSanitized := sanitizeAsyncPanicValue("prefix " + strings.Repeat("x", asyncPanicValueMaxRunes+100))
	if len([]rune(longSanitized)) > asyncPanicValueMaxRunes {
		t.Fatalf("expected truncated value <= %d runes, got %d", asyncPanicValueMaxRunes, len([]rune(longSanitized)))
	}
	if longSanitized2 := sanitizeAsyncPanicValue(longSanitized); longSanitized2 != longSanitized {
		t.Fatalf("expected truncated value to be idempotent:\n1st: %q\n2nd: %q", longSanitized, longSanitized2)
	}

	// C1 控制字符（U+0080–U+009F，含 U+009B）应全部归为空格
	var c1Builder strings.Builder
	c1Builder.WriteString("before")
	for r := rune(0x80); r <= 0x9f; r++ {
		c1Builder.WriteRune(r)
	}
	c1Builder.WriteString("after")
	c1Sanitized := sanitizeAsyncPanicValue(c1Builder.String())
	for _, r := range c1Sanitized {
		if unicode.IsControl(r) {
			t.Fatalf("expected all C1 control runes stripped, found %U in %q", r, c1Sanitized)
		}
	}
	if c1Sanitized != "before after" {
		t.Fatalf("expected C1 controls collapsed to single space, got %q", c1Sanitized)
	}

	// 真实 startAsync panic 写盘验证：覆盖前缀绕过、Unicode ſ、带空白 Digest、Cookie 逗号/折行、内部撇号路径与 _password/单引号撇号
	realStartAsyncCases := []struct {
		name     string
		payload  string
		mustHave []string
		mustNot  []string
	}{
		{
			name:     "redacted_prefix_bypass_headers",
			payload:  "Authorization: [REDACTED] disk-auth-space-D1\nCookie: [REDACTED] disk-cookie-space-D2\nX-Request-Id: req-disk-prefix",
			mustHave: []string{"Authorization: [REDACTED] Cookie: [REDACTED] X-Request-Id: req-disk-prefix"},
			mustNot:  []string{"disk-auth-space-D1", "disk-cookie-space-D2"},
		},
		{
			name:     "redacted_prefix_bypass_kv",
			payload:  "password=[REDACTED]disk-leak-R1,user=bob password=[REDACTED],disk-leak-R2 password=[REDACTED];disk-leak-R3",
			mustHave: []string{"password=[REDACTED],user=bob", "password=[REDACTED]"},
			mustNot:  []string{"disk-leak-R1", "disk-leak-R2", "disk-leak-R3"},
		},
		{
			name:     "auth_custom_unicode_dpop_ssws",
			payload:  "Authorization: Custom+V1 disk-custom-secret-S1\nAuthorization: Ba\u017fic disk-unicode-basic-U1\nAuthorization: Dige\u017ft username=\"disk-uni-u\", response=\"disk-unicode-digest-U2\"\nAuthorization: DPoP disk-dpop-secret-S2\nAuthorization: SSWS disk-ssws-secret-S3\nX-Request-Id: req-disk-1",
			mustHave: []string{"Authorization: [REDACTED]", "X-Request-Id: req-disk-1"},
			mustNot:  []string{"disk-custom-secret-S1", "disk-unicode-basic-U1", "disk-uni-u", "disk-unicode-digest-U2", "disk-dpop-secret-S2", "disk-ssws-secret-S3"},
		},
		{
			name:     "auth_hawk_mac_digest_bws",
			payload:  "Authorization: Hawk id = \"disk-hawk-id-S4\", mac = \"disk-hawk-mac-S5\"\nAuthorization: MAC id=\"disk-mac-id-S6\", mac=\"disk-mac-sig-S7\"\nAuthorization: Digest key = \"disk-digest-u-S8\", response = \"leak-digest-space-eq-S10\", nonce = \"disk-digest-n-S10\"\nX-Request-Id: req-disk-2",
			mustHave: []string{"Authorization: [REDACTED]", "X-Request-Id: req-disk-2"},
			mustNot:  []string{"disk-hawk-id-S4", "disk-hawk-mac-S5", "disk-mac-id-S6", "disk-mac-sig-S7", "disk-digest-u-S8", "leak-digest-space-eq-S10", "disk-digest-n-S10"},
		},
		{
			name:     "cookie_comma_brace_and_folded_sid2",
			payload:  "Cookie: \"sid=disk-c1\", sid2=disk-cookie-comma-C1\nCookie: \"sid=disk-c2\"}; sid2=disk-cookie-brace-C2\nCookie: \"sid=disk-c3\"\r\n sid2:disk-cookie-fold-C3\r\nX-Request-Id: req-disk-cookie",
			mustHave: []string{"Cookie: [REDACTED]", "X-Request-Id: req-disk-cookie"},
			mustNot:  []string{"disk-c1", "disk-cookie-comma-C1", "disk-c2", "disk-cookie-brace-C2", "disk-c3", "disk-cookie-fold-C3"},
		},
		{
			name:     "apostrophe_path_and_kv_boundaries",
			payload:  "open 'C:\\Users\\alice\\Rock' n Roll\\disk-rock-D11.ics' N/A _password=disk-under-K1 password='it's-leak-K3' publicKey=pub-keep-1 authMethod=oauth2 passwordPolicy=strict signatureAlgorithm=RS256 Token expired",
			mustHave: []string{"open [REDACTED_PATH] N/A", "_password=[REDACTED]", "password='[REDACTED]'", "publicKey=pub-keep-1", "authMethod=oauth2", "passwordPolicy=strict", "signatureAlgorithm=RS256", "Token expired"},
			mustNot:  []string{"disk-rock-D11.ics", "disk-under-K1", "s-leak-K3"},
		},
		{
			name:     "unquoted_kv_brace_space_and_lowercase_header_colon_disk",
			payload:  "password=abc} disk-brace-tail-R11\npassword=correct horse-battery-disk-R11\npassword=[REDACTED] disk-marker-space-R11\nAuthorization: Bearer tok-disk-R11 other:disk-auth-tail-R11\nCookie: sid=ck-disk-R11 other:disk-cookie-tail-R11\nX-Request-Id: req-disk-R11",
			mustHave: []string{"password=[REDACTED]", "Authorization: [REDACTED]", "Cookie: [REDACTED]", "X-Request-Id: req-disk-R11"},
			mustNot:  []string{"disk-brace-tail-R11", "horse-battery-disk-R11", "disk-marker-space-R11", "tok-disk-R11", "disk-auth-tail-R11", "ck-disk-R11", "disk-cookie-tail-R11"},
		},
		{
			name:     "path_ratio_and_2fa_keys_disk",
			payload:  "open /home/aliceR11/archive.old 1/3\n2fa_token=disk-2fa-R11 apikeys=disk-pl-R11",
			mustHave: []string{"[REDACTED_PATH]", "2fa_token=[REDACTED]", "apikeys=[REDACTED]"},
			mustNot:  []string{"aliceR11", "archive.old", "1/3", "disk-2fa-R11", "disk-pl-R11"},
		},
		{
			name:     "bare_unicode_auth_schemes_disk",
			payload:  "Ba\u017fic bare-disk-basic-R11\nDige\u017ft username=\"bare-disk-u\", response=\"bare-disk-digest-R11\"",
			mustHave: []string{"Ba\u017fic [REDACTED]", "Dige\u017ft [REDACTED]"},
			mustNot:  []string{"bare-disk-basic-R11", "bare-disk-u", "bare-disk-digest-R11"},
		},
	}
	for _, rc := range realStartAsyncCases {
		realApp := newTestApp(t)
		realApp.Data = t.TempDir()
		realApp.onApplyAsync = func(fn func()) { fn() }
		payload := rc.payload
		realApp.startAsync(func() {
			panic(payload)
		})
		deadline := time.Now().Add(2 * time.Second)
		for realApp.asyncRequests.Load() != 0 {
			if time.Now().After(deadline) {
				t.Fatalf("real startAsync disk redaction test %s stuck at asyncRequests=%d", rc.name, realApp.asyncRequests.Load())
			}
			time.Sleep(5 * time.Millisecond)
		}
		realDiskData, err := os.ReadFile(asyncPanicLogPath(realApp.Data))
		if err != nil {
			t.Fatalf("real startAsync %s: failed to read panic log: %v", rc.name, err)
		}
		realDiskText := string(realDiskData)
		for _, bad := range rc.mustNot {
			if strings.Contains(realDiskText, bad) {
				t.Fatalf("real startAsync %s: expected %q redacted in panic log:\n%s", rc.name, bad, realDiskText)
			}
		}
		for _, want := range rc.mustHave {
			if !strings.Contains(realDiskText, want) {
				t.Fatalf("real startAsync %s: expected %q in panic log:\n%s", rc.name, want, realDiskText)
			}
		}
	}

	// 验证上述对抗样例通过真实写盘路径落入独立用例日志文件后同样零泄漏（按用例隔离落盘文件，杜绝跨用例键名/子串碰撞）
	diskDir := t.TempDir()
	for i, tc := range adversarialCases {
		caseLogPath := filepath.Join(diskDir, fmt.Sprintf("%02d-%s.log", i, tc.name))
		summary := formatAsyncPanicSummary(tc.input, nil)
		if err := appendBoundedAsyncPanicLog(caseLogPath, summary, asyncPanicLogMaxBytes); err != nil {
			t.Fatalf("case %s: appendBoundedAsyncPanicLog failed: %v", tc.name, err)
		}
		diskData, err := os.ReadFile(caseLogPath)
		if err != nil {
			t.Fatalf("case %s: failed to read on-disk panic log: %v", tc.name, err)
		}
		line := strings.TrimSpace(string(diskData))
		for _, secret := range tc.leaked {
			if strings.Contains(line, secret) {
				t.Fatalf("case %s: expected secret %q not to appear in on-disk log:\n%s", tc.name, secret, line)
			}
		}
		if !strings.Contains(line, tc.marker) {
			t.Fatalf("case %s: expected %s marker in on-disk log:\n%s", tc.name, tc.marker, line)
		}
	}

	dir := t.TempDir()
	logPath := asyncPanicLogPath(dir)
	wantPath := filepath.Join(dir, "logs", "async-panic.log")
	if logPath != wantPath {
		t.Fatalf("asyncPanicLogPath mismatch: got %q want %q", logPath, wantPath)
	}

	const smallLimit int64 = 120
	entry := "[2026-12-21T00:00:00Z] async panic: sample-entry-0123456789\n"
	for i := 0; i < 4; i++ {
		if err := appendBoundedAsyncPanicLog(logPath, entry, smallLimit); err != nil {
			t.Fatalf("appendBoundedAsyncPanicLog(%d) failed: %v", i, err)
		}
	}

	curInfo, err := os.Stat(logPath)
	if err != nil {
		t.Fatalf("expected active panic log file to exist: %v", err)
	}
	if curInfo.Size() > smallLimit {
		t.Fatalf("expected active panic log size <= %d, got %d", smallLimit, curInfo.Size())
	}
	if _, err := os.Stat(logPath + ".1"); err != nil {
		t.Fatalf("expected rotated backup log %q to exist: %v", logPath+".1", err)
	}

	// 单条超限写入：覆盖 max=1..120 多字节 UTF-8、121B->120B 与 4096B 单条上限，及注入 CR/LF/C1 后仅一条物理日志行
	multiByteEntry := "[2026-12-21T00:00:00Z] async panic: " + strings.Repeat("中", 80) + "\n"
	for limit := 1; limit <= 120; limit++ {
		got := truncateUTF8Bytes(multiByteEntry, limit)
		if len(got) > limit {
			t.Fatalf("truncateUTF8Bytes(limit=%d): len=%d > limit", limit, len(got))
		}
		if !utf8.ValidString(got) {
			t.Fatalf("truncateUTF8Bytes(limit=%d): invalid UTF-8", limit)
		}
	}
	oversizePath := filepath.Join(t.TempDir(), "logs", "oversize.log")
	entry121 := strings.Repeat("a", 120) + "\n"
	if err := appendBoundedAsyncPanicLog(oversizePath, entry121, 120); err != nil {
		t.Fatalf("appendBoundedAsyncPanicLog(121->120) failed: %v", err)
	}
	oversizeBytes, err := os.ReadFile(oversizePath)
	if err != nil {
		t.Fatalf("failed to read oversize log: %v", err)
	}
	if len(oversizeBytes) > 120 || !utf8.Valid(oversizeBytes) {
		t.Fatalf("expected 121B entry truncated to <=120B valid UTF-8, got %d valid=%v", len(oversizeBytes), utf8.Valid(oversizeBytes))
	}
	hugeSummary := formatAsyncPanicSummary("boom", []byte(strings.Repeat("goroutine 1: "+strings.Repeat("中", 200)+"\n", 30)))
	if len(hugeSummary) > asyncPanicEntryMaxBytes || !utf8.ValidString(hugeSummary) {
		t.Fatalf("expected formatAsyncPanicSummary <= %d bytes valid UTF-8, got %d", asyncPanicEntryMaxBytes, len(hugeSummary))
	}
	injectedSummary := formatAsyncPanicSummary("line1\r\nline2\nline3\u0085line4\u009b[31m", nil)
	if trimmed := strings.TrimSuffix(injectedSummary, "\n"); strings.ContainsAny(trimmed, "\r\n") {
		t.Fatalf("expected CR/LF/C1 injected panic value to produce a single physical log line, got %q", injectedSummary)
	}
}

func TestAsyncPanicFastPathGuardsMatchRegexes(t *testing.T) {
	samples := []string{
		"Cookie: sid=1",
		"Set-Cookie: sid=1",
		"Authorization: Bearer abc",
		"Proxy-Authorization: Basic dXNlcjpwYXNz",
		"\"Authorization\": \"Bearer abc\"",
		"Bearer tok1234",
		"Basic dXNlcjpwYXNz",
		"Ba\u017fic dXNlcjpwYXNz",
		"Digest username=\"u\"",
		"Dige\u017ft username=\"u\"",
		"Token abc_1234",
		"https://u:p@example.com/a",
		"password=123",
		"2fa_token=123",
		"1password=123",
		"0_auth=123",
		"\"secret\": \"v\"",
		"eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0NTY3ODkwIn0.SflKxwRJSMeKKF2QT4fwpMeJf36POk6yJV_adQssw5c",
		"AKIAIOSFODNN7EXAMPLE",
		"github_pat_1234567890abcdef1234",
		"sk-1234567890",
		"ghp_1234567890",
		"glpat-1234567890",
		"AIzaSyA1234567890abcdefg",
		"xoxb-1234567890",
		"C:\\Users\\alice\\a.ics",
		"路径C:\\Users\\alice\\a.ics",
		"\\Users\\alice\\a.ics",
		"/home/alice/a.ics",
		"/workspace/a/b.ics",
		"/data/a/b.ics",
		"/Applications/App/a.ics",
		"\\\\server\\share\\a.ics",
		"[REDACTED_PATH]/a.ics",
	}
	for _, s := range samples {
		lower := asciiFoldLongSLower(s)
		if rePanicHeaderKey.MatchString(s) && !hasAnySubstring(lower, "cookie", "authorization") {
			t.Fatalf("header fast-path guard missed regex match for %q", s)
		}
		if rePanicAuthScheme.MatchString(s) && !hasAnySubstring(lower, "bearer", "basic", "digest", "token") {
			t.Fatalf("auth-scheme fast-path guard missed regex match for %q", s)
		}
		if rePanicURLCreds.MatchString(s) && !strings.Contains(s, "://") {
			t.Fatalf("url fast-path guard missed regex match for %q", s)
		}
		if rePanicKVKeyCandidate.MatchString(s) && strings.IndexAny(s, ":=") < 0 {
			t.Fatalf("kv fast-path guard missed regex match for %q", s)
		}
		if rePanicTokenPrefix.MatchString(s) && !hasAnySubstring(s, "eyJ", "AKIA", "github_pat_", "sk-", "gh", "glpat-", "AIza", "xox") {
			t.Fatalf("token-prefix fast-path guard missed regex match for %q", s)
		}
		if rePanicPathStart.MatchString(s) && strings.IndexAny(s, `/\`) < 0 {
			t.Fatalf("path fast-path guard missed regex match for %q", s)
		}
	}
}

func TestAsyncPanicSanitizationIdempotencyFuzz(t *testing.T) {
	// Explicit minimal counterexamples first
	minimal := []string{
		`password="",/home/alice/a.ics`,
		`password="abc",[REDACTED_PATH]`,
		`Cookie: sid=abc C:\Users\alice\a.ics`,
		`Authorization: Custom firstword C:\Users\alice\a.ics`,
		"Authorization: Basic dXNlcjpwYXNz\r\nX-Request-Id: req-visible",
		"password=abc\nforged-line",
		"password=abc\nuser=bob",
		"Cookie: sid=abc\nforged-line",
		"Cookie: sid=abc\nX-Request-Id: req-visible",
		`[C:\Users\alice\a.ics]\`,
		`[REDACTED_PATH][C:\Users\alice\a.ics]\<`,
		`"/home/alice/a.ics"/tail`,
		"token=\r\n\\Users\\alice\\a.ics",
		"password=\r\n password=\"abc\"",
		"tokenType=Bearer\r\n :token=",
	}
	for _, in := range minimal {
		once1 := sanitizeAsyncPanicOnce(in)
		once2 := sanitizeAsyncPanicOnce(once1)
		if once2 != once1 {
			t.Fatalf("minimal case not 1-pass idempotent:\nin:  %q\n1st: %q\n2nd: %q", in, once1, once2)
		}
		val1 := sanitizeAsyncPanicValue(in)
		val2 := sanitizeAsyncPanicValue(val1)
		if val2 != val1 {
			t.Fatalf("minimal case not value-idempotent:\nin:  %q\n1st: %q\n2nd: %q", in, val1, val2)
		}
	}

	rng := rand.New(rand.NewSource(20261222))
	tokens := []string{
		`password=""`,
		`password="sec"`,
		`password="sec"tail`,
		`password="sec" tail`,
		`password='it's-sec'`,
		`password=abc} tail`,
		`password=correct horse`,
		`password=[REDACTED] tail`,
		`password=[REDACTED]`,
		`2fa_token=123456`,
		`1password=abc`,
		`0_auth=abc`,
		`apikeys=k1,k2`,
		`authMethod=oauth2`,
		`authMode=pkce`,
		`passwordPolicy=strict`,
		`signatureAlgorithm=RS256`,
		`hmacAlgorithm=SHA256`,
		`credStatus=ok`,
		`Token expired`,
		`Token abc_123`,
		`Ba` + "\u017f" + `ic dXNlcjpwYXNz`,
		`Dige` + "\u017f" + `t username="u", response="r"`,
		`Authorization: Bearer tok other:tail`,
		`Authorization: [REDACTED] tail`,
		`"Authorization": "Bearer tok"`,
		`Cookie: sid=abc other:tail`,
		`Cookie: "sid=abc"; theme=dark`,
		`"Cookie": "sid=abc"`,
		`X-Request-Id: req-1`,
		`/home/alice/a.ics`,
		`/home/alice/archive.old 1/3`,
		`/home/alice/calendar.ics read/write`,
		`C:\Users\alice\a.ics`,
		`[C:\Users\alice\a.ics]`,
		`</home/alice/a.ics>`,
		`'C:\Users\alice\Rock' n Roll\a.ics'`,
		`(path=C:\Users\alice\a.ics)`,
		`[REDACTED_PATH]`,
		`[REDACTED]`,
		`,`,
		`;`,
		` `,
		"\n",
		"\r\n ",
		`}`,
		`)`,
		`]`,
		`"`,
		`'`,
		`user=bob`,
		`status=500`,
		`N/A`,
		`https://u:p@example.com/x`,
		strings.Repeat("a", 64),
	}
	for i := 0; i < 20000; i++ {
		count := 1 + rng.Intn(8)
		var b strings.Builder
		for j := 0; j < count; j++ {
			b.WriteString(tokens[rng.Intn(len(tokens))])
		}
		in := b.String()
		once1 := sanitizeAsyncPanicOnce(in)
		once2 := sanitizeAsyncPanicOnce(once1)
		if once2 != once1 {
			t.Fatalf("fuzz case %d not 1-pass idempotent:\nin:  %q\n1st: %q\n2nd: %q", i, in, once1, once2)
		}
		got1 := sanitizeAsyncPanicValue(in)
		got2 := sanitizeAsyncPanicValue(got1)
		if got2 != got1 {
			t.Fatalf("fuzz case %d not idempotent:\nin:  %q\n1st: %q\n2nd: %q", i, in, got1, got2)
		}
	}
}

func TestStartAsyncPanicResetsWorkflowCommandAndIslandState(t *testing.T) {
	a := newTestApp(t)
	a.Connected = true
	var uiMu sync.Mutex
	a.onApplyAsync = func(fn func()) {
		uiMu.Lock()
		defer uiMu.Unlock()
		fn()
	}
	a.onAsyncPanicLog = func(string) {}

	var reqMu sync.Mutex
	var calledCmds []string
	a.onAsyncRequest = func(name string, _ any) (map[string]any, error) {
		reqMu.Lock()
		calledCmds = append(calledCmds, name)
		reqMu.Unlock()
		panic("simulated island.Request panic for " + name)
	}

	waitZero := func(label string) {
		t.Helper()
		deadline := time.Now().Add(2 * time.Second)
		for a.asyncRequests.Load() != 0 {
			if time.Now().After(deadline) {
				t.Fatalf("%s: expected asyncRequests=0 after panic, stuck at %d", label, a.asyncRequests.Load())
			}
			time.Sleep(5 * time.Millisecond)
		}
	}

	// 1. 真实入口 saveWorkflow60()：触发异步 workflowTemplateSave panic，验证 edit.pending 复位且给出错误提示
	prevWorkflowUI := workflowUI
	t.Cleanup(func() { workflowUI = prevWorkflowUI })
	workflowUI.templateID = "tpl-panic-test"
	workflowUI.templateName = "测试流程"
	workflowUI.stages = []wfStageDraft{
		{Name: "专注", Minutes: 25},
		{Name: "休息", Minutes: 5},
	}
	a.workflowEdit60 = workflowEdit60{}
	a.saveWorkflow60()
	waitZero("saveWorkflow60")
	uiMu.Lock()
	wfPending, wfMsg := a.workflowEdit60.pending, a.workflowEdit60.message
	uiMu.Unlock()
	if wfPending || wfMsg == "" {
		t.Fatalf("expected saveWorkflow60 pending=false and error message after panic, got pending=%v msg=%q", wfPending, wfMsg)
	}

	// 2. 真实入口 command("updateReview") 与 command("updateDownload")：验证 updateReviewLoading / updateDownloading 复位
	a.updateReviewLoading = true
	a.updateDownloading = true
	a.toast = ""
	a.command("updateReview", nil)
	waitZero("command(updateReview)")
	a.command("updateDownload", nil)
	waitZero("command(updateDownload)")
	uiMu.Lock()
	revLoading, dlLoading, cmdToast := a.updateReviewLoading, a.updateDownloading, a.toast
	uiMu.Unlock()
	if revLoading || dlLoading || cmdToast == "" {
		t.Fatalf("expected command() update flags reset and toast set after panic, got review=%v downloading=%v toast=%q", revLoading, dlLoading, cmdToast)
	}

	// 3. 真实入口 applyIsland60()：验证异步 sendIslandApply60 panic 后 finishIslandApply60 将 dirty 恢复为 true
	a.toast = ""
	a.ensureIslandDraft60()
	a.islandDraft.dirty = true
	a.applyIsland60()
	waitZero("applyIsland60")
	uiMu.Lock()
	dirty, islandToast := a.islandDraft.dirty, a.toast
	uiMu.Unlock()
	if !dirty || islandToast == "" {
		t.Fatalf("expected applyIsland60 islandDraft.dirty=true and failure toast after panic, got dirty=%v toast=%q", dirty, islandToast)
	}

	// 4. 真实入口 runBackupIPC()：验证异步备份请求 panic 后 backup.busy 复位且 statusError=true
	a.backup.busy = false
	a.backup.statusError = false
	a.backup.statusText = ""
	a.runBackupIPC("exportConfigBackup", map[string]any{"path": "backup.json"}, func(map[string]any, error) {})
	waitZero("runBackupIPC")
	uiMu.Lock()
	bkBusy, bkErr, bkText := a.backup.busy, a.backup.statusError, a.backup.statusText
	uiMu.Unlock()
	if bkBusy || !bkErr || bkText == "" {
		t.Fatalf("expected runBackupIPC busy=false, statusError=true, statusText!=empty after panic, got busy=%v err=%v text=%q", bkBusy, bkErr, bkText)
	}

	// 确认所有真实入口均确实命中了异步 island.Request 路径
	reqMu.Lock()
	gotCmds := slices.Clone(calledCmds)
	reqMu.Unlock()
	for _, want := range []string{"workflowTemplateSave", "updateReview", "updateDownload", "update", "exportConfigBackup"} {
		if !slices.Contains(gotCmds, want) {
			t.Fatalf("expected real entry point to invoke async request %q, got %v", want, gotCmds)
		}
	}
}

func TestPreviewLoadersBackoffAfterPanicNoRetryStorm(t *testing.T) {
	a := newTestApp(t)
	var uiMu sync.Mutex
	a.onApplyAsync = func(fn func()) {
		uiMu.Lock()
		defer uiMu.Unlock()
		fn()
	}
	a.onAsyncPanicLog = func(string) {}

	waitZero := func(label string) {
		t.Helper()
		deadline := time.Now().Add(2 * time.Second)
		for a.asyncRequests.Load() != 0 {
			if time.Now().After(deadline) {
				t.Fatalf("%s: expected asyncRequests=0, stuck at %d", label, a.asyncRequests.Load())
			}
			time.Sleep(5 * time.Millisecond)
		}
	}

	// 1. progress_preview: 持续 panic 时连续重绘 10 帧，仅应启动 1 次，不形成重试风暴
	var progressCalls atomic.Int32
	pState := &progressPreviewState{}
	pKey := progressPreviewKey{Width: 320, Bar: "Normal", Thumb: "Pill"}
	baseTime := time.Now()
	for frame := 0; frame < 10; frame++ {
		uiMu.Lock()
		label, _ := a.triggerProgressPreviewLoad(pState, pKey, baseTime.Add(time.Duration(frame)*16*time.Millisecond), func(progressPreviewKey) *ui.Bitmap {
			progressCalls.Add(1)
			panic("simulated persistent progress preview panic")
		})
		uiMu.Unlock()
		waitZero("progress_preview")
		if frame > 0 && label != "原生预览暂不可用" {
			t.Fatalf("frame %d: expected backoff label, got %q", frame, label)
		}
	}
	if got := progressCalls.Load(); got != 1 {
		t.Fatalf("expected progress preview panicking loader to run once across 10 frames, got %d", got)
	}
	uiMu.Lock()
	pLoading := pState.loading
	pRetry := pState.retry
	uiMu.Unlock()
	if pLoading {
		t.Fatal("expected progressPreviewState.loading=false after panic")
	}
	if !pRetry.After(baseTime) {
		t.Fatalf("expected progressPreviewState.retry in the future, got %v", pRetry)
	}

	// 2. app_folder_editor: 持续 panic 时连续重绘 10 帧，仅应启动 1 次，并设置错误提示
	var folderCalls atomic.Int32
	fState := &appFolderEditor{items: "App|C:\\app.exe|C:\\icon.png"}
	items := []string{fState.items}
	for frame := 0; frame < 10; frame++ {
		uiMu.Lock()
		a.triggerAppFolderPreviewLoad(fState, items, baseTime.Add(time.Duration(frame)*16*time.Millisecond), func([]string) map[string]*ui.Bitmap {
			folderCalls.Add(1)
			panic("simulated persistent app folder preview panic")
		})
		uiMu.Unlock()
		waitZero("app_folder_editor")
	}
	if got := folderCalls.Load(); got != 1 {
		t.Fatalf("expected app folder panicking loader to run once across 10 frames, got %d", got)
	}
	uiMu.Lock()
	fLoading, fErr, fFailed := fState.loading, fState.previewErr, fState.failedItems
	uiMu.Unlock()
	if fLoading || fErr == "" || fFailed != fState.items {
		t.Fatalf("expected loading=false, previewErr set, and failedItems recorded, got loading=%v err=%q failed=%q", fLoading, fErr, fFailed)
	}

	// 输入变化后应允许重新触发加载
	fState.items = "Other|C:\\other.exe|"
	uiMu.Lock()
	startedAfterEdit := a.triggerAppFolderPreviewLoad(fState, []string{fState.items}, baseTime.Add(time.Second), func([]string) map[string]*ui.Bitmap {
		folderCalls.Add(1)
		return map[string]*ui.Bitmap{}
	})
	uiMu.Unlock()
	waitZero("app_folder_editor_recovery")
	if !startedAfterEdit || folderCalls.Load() != 2 {
		t.Fatalf("expected preview loader to resume after input change, started=%v calls=%d", startedAfterEdit, folderCalls.Load())
	}
}

func TestAsyncPanicSanitizationLinearPerformance(t *testing.T) {
	spaces := strings.Repeat(" ", 128*1024)
	altSpaces := strings.Repeat("a ", 64*1024)
	cases := []struct {
		name  string
		input string
	}{
		{"kv_128k_spaces", "password=sec" + spaces + "end"},
		{"kv_128k_alt", "password=" + altSpaces},
		{"cookie_128k_spaces", "Cookie: sid=abc" + spaces + "end"},
		{"cookie_128k_alt", "Cookie: " + altSpaces},
		{"path_128k_spaces", `open C:\Users\alice\` + spaces + `file.ics`},
		{"path_128k_alt", `open C:\Users\alice\` + altSpaces + `file.ics`},
	}
	for _, tc := range cases {
		start := time.Now()
		got := sanitizeAsyncPanicValue(tc.input)
		elapsed := time.Since(start)
		if !strings.Contains(got, "[REDACTED") {
			t.Fatalf("%s: expected redaction marker in output %q", tc.name, got)
		}
		// 线性扫描在非 race 下约数毫秒～数十毫秒，即使在高负载 windows-latest CI runner / -race 下也远低于 3s（原 O(n^2) 在 128KiB 下实测 >2.4s，-race 下 >10s）。
		if elapsed > 3*time.Second {
			t.Fatalf("%s: sanitization took %v, expected linear-time execution", tc.name, elapsed)
		}
	}
}

func BenchmarkSanitizeAsyncPanicValue(b *testing.B) {
	sizes := []struct {
		name string
		n    int
	}{
		{"4KiB", 4 * 1024},
		{"128KiB", 128 * 1024},
	}
	for _, sz := range sizes {
		spaces := strings.Repeat(" ", sz.n)
		inputs := []struct {
			kind string
			data string
		}{
			{"KV", "password=sec" + spaces + "end"},
			{"Cookie", "Cookie: sid=abc" + spaces + "end"},
			{"Path", `open C:\Users\alice\` + spaces + `file.ics`},
		}
		for _, in := range inputs {
			b.Run(in.kind+"_"+sz.name, func(b *testing.B) {
				b.SetBytes(int64(len(in.data)))
				b.ResetTimer()
				for i := 0; i < b.N; i++ {
					_ = sanitizeAsyncPanicValue(in.data)
				}
			})
		}
	}
}
