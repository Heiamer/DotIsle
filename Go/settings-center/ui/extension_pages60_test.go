package ui

import (
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

type sentCommand struct {
	name  string
	value map[string]any
}

func extensionTester60(t *testing.T, page int, state map[string]any) (*App, *ui.Tester, *[]sentCommand) {
	t.Helper()
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60, a.Connected, a.Page = true, true, page
	a.State["pendingPage"] = ""
	a.settings()["StartupSignatureEnabled"] = false
	for key, value := range state {
		a.State[key] = value
	}
	var sent []sentCommand
	a.onCommand = func(name string, value any) {
		args, _ := value.(map[string]any)
		sent = append(sent, sentCommand{name, args})
	}
	tt := ui.NewTester(a.View, 1220, 1600)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true, TextScale: 1})
	tt.Frame()
	tt.Frame()
	return a, tt, &sent
}

func quotaState(readings ...any) map[string]any {
	return map[string]any{"aiQuota": map[string]any{
		"settings": map[string]any{"enabled": true, "codex": true, "fiveHour": 20.0, "weekly": 10.0},
		"catalog":  fullCapabilityCatalogFixture(), "readings": readings,
		"profiles": []any{map[string]any{"id": "p1", "provider": "newapi", "name": "工作中转站"}},
	}}
}

func quotaReading(provider, name string, remaining float64) any {
	return map[string]any{"provider": provider, "name": name, "status": "已连接", "metrics": []any{
		map[string]any{"label": "5 小时", "value": "x", "remaining": remaining, "resetAt": float64(time.Now().Add(90 * time.Minute).Unix())}}}
}

func TestQuotaShowsWhatNeedsAttentionFirst(t *testing.T) {
	_, tt, _ := extensionTester60(t, PageQuota60, quotaState(
		quotaReading("codex", "甲", 80), quotaReading("claude", "乙", 5),
		map[string]any{"provider": "cursor", "name": "丙", "status": "登录凭证失效，需重新授权"}))
	at := func(text string) float32 {
		t.Helper()
		bounds, ok := tt.Find(text)
		if !ok {
			t.Fatalf("missing %q: %v", text, tt.Texts())
		}
		return bounds.Y*10000 + bounds.X
	}
	if !(at("丙") < at("乙") && at("乙") < at("甲")) {
		t.Fatal("failed and nearly used up sources must come first")
	}
	for _, want := range []string{"剩 5%", "剩 80%"} {
		if !tt.HasText(want) {
			t.Fatalf("missing %q", want)
		}
	}
}

func TestQuotaApprovalComesBeforeTheNumbers(t *testing.T) {
	state := quotaState(quotaReading("codex", "甲", 80))
	session := map[string]any{"id": "s", "name": "Claude Code", "status": "thinking"}
	state["aiSessions"] = map[string]any{"settings": map[string]any{"enabled": true}, "sessions": []any{session}}
	a, tt, _ := extensionTester60(t, PageQuota60, state)
	above := func() bool {
		sessions, _ := tt.Find("AI 会话追踪")
		card, _ := tt.Find("甲")
		return sessions.Y < card.Y
	}
	if above() {
		t.Fatal("sessions push the quota down although nothing waits")
	}
	session["status"], session["canApprove"] = "waiting_approval", true
	a.Refresh()
	tt.Frame()
	tt.Frame()
	if !above() {
		t.Fatal("a waiting approval is below the numbers")
	}
}

func TestQuotaAddingASourceReturnsToThePage(t *testing.T) {
	a, tt, sent := extensionTester60(t, PageQuota60, quotaState())
	mailClick(t, tt, "来源与接入")
	mailClick(t, tt, "添加 DeepSeek")
	if !a.quotaSources.open || a.quotaSources.selected != "deepseek" {
		t.Fatal("the source form did not open")
	}
	if _, ok := tt.Find("额度 API 密钥"); !ok {
		t.Fatal("the form has no key field")
	}
	mailClick(t, tt, "返回来源列表")
	if a.quotaSources.open {
		t.Fatal("going back opened a second list of sources")
	}
	mailClick(t, tt, "移除来源 工作中转站")
	if len(*sent) != 0 {
		t.Fatal("one click removed a source")
	}
	mailClick(t, tt, "移除来源 工作中转站")
	if len(*sent) != 1 || (*sent)[0].name != "aiQuotaSourceRemove" || (*sent)[0].value["id"] != "p1" {
		t.Fatalf("sent %v", *sent)
	}
}

func TestCalendarRemovingNeedsConfirmationThatExpires(t *testing.T) {
	a, tt, sent := extensionTester60(t, PageCalendar60, map[string]any{"calendarSync": map[string]any{
		"settings": map[string]any{"enabled": true}, "sources": []any{map[string]any{"id": "work", "name": "工作", "kind": "ics", "url": "https://a.test/x.ics"}}}})
	mailClick(t, tt, "移除日历 工作")
	a.navigate(PageIsland60)
	tt.Frame()
	a.navigate(PageCalendar60)
	tt.Frame()
	tt.Frame()
	mailClick(t, tt, "移除日历 工作")
	if len(*sent) != 0 {
		t.Fatal("the confirmation outlived the page")
	}
	mailClick(t, tt, "移除日历 工作")
	if len(*sent) != 1 || (*sent)[0].name != "calendarSourceRemove" {
		t.Fatalf("sent %v", *sent)
	}
}

func TestCalendarPasswordIsForgotten(t *testing.T) {
	a, tt, _ := extensionTester60(t, PageCalendar60, map[string]any{"calendarSync": map[string]any{"settings": map[string]any{"enabled": true}}})
	mailClick(t, tt, "导入 Apple iCloud")
	a.calendarForm.secret = "app-password"
	a.Refresh()
	tt.Frame()
	mailClick(t, tt, "返回")
	if a.calendarForm.secret != "" || a.signals().strSigs["cal-密码或令牌"].Peek() != "" {
		t.Fatal("the password is still held after leaving the form")
	}
}

func TestNotificationBannerOnlyWhenNothingArrives(t *testing.T) {
	a, tt, _ := extensionTester60(t, PageNotifications, nil)
	for access, want := range map[string]bool{"allowed": false, "wpn_db": false, "off": false, "": false, "denied": true, "unavailable": true} {
		a.State["notificationState"] = map[string]any{"access": access, "message": "原因"}
		a.Refresh()
		tt.Frame()
		tt.Frame()
		if tt.HasText("收不到系统通知") != want {
			t.Errorf("access %q: banner = %v", access, !want)
		}
	}
}

func TestNotificationRecordsAreGroupedByDay(t *testing.T) {
	event := func(id, date string) any {
		return map[string]any{"id": id, "kind": "notice", "title": id, "date": date, "clock": "09:00"}
	}
	_, tt, _ := extensionTester60(t, PageNotifications, map[string]any{"today": "2027-01-01",
		"notificationHistory": []any{event("a", "2027-01-01"), event("b", "2026-12-31"), event("c", "2026-12-20")}})
	for _, want := range []string{"今天", "昨天", "12月20日"} {
		if !tt.HasText(want) {
			t.Fatalf("missing %q: %v", want, tt.Texts())
		}
	}
}

func TestStandReminderTypingSurvivesRefresh(t *testing.T) {
	a, tt, sent := extensionTester60(t, PageHydration60, map[string]any{"reminderPlugins": map[string]any{
		"hydration": map[string]any{"enabled": true}, "sedentary": map[string]any{"enabled": true, "minutes": 45.0}}})
	mailFocus(t, tt, "久坐分钟")
	tt.Key(ui.Cmd, ui.KeyA)
	tt.Type("7")
	a.Refresh()
	tt.Frame()
	tt.Frame()
	tt.Type("5")
	tt.Frame()
	mailClick(t, tt, "保存久坐间隔")
	if len(*sent) != 1 || (*sent)[0].value["minutes"] != 75 {
		t.Fatalf("sent %v, draft %q", *sent, a.reminderFields[0].text)
	}
}
