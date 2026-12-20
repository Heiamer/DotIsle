// ICS / CalDAV Calendar Sync panel wired end-to-end to settings.json ("CalendarSync")
// and Cpp/island-core Named Pipe IPC (setCalendarConfig, addCalendarSource,
// removeCalendarSource, setCalendarSourceEnabled, syncCalendarNow).
package ui

import (
	"fmt"
	"strings"

	"dotisle/settings/i18n"
	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

const tabCalendarSync uint8 = 13

type calendarDraftState struct {
	sourceType    string // "IcsUrl" | "CalDav" | "LocalIcsFile"
	name          string
	url           string
	username      string
	credentialRef string
}

func (a *App) calendarDraft() *calendarDraftState {
	if a.calDraft == nil {
		a.calDraft = &calendarDraftState{sourceType: "IcsUrl"}
	}
	if a.calDraft.sourceType == "" {
		a.calDraft.sourceType = "IcsUrl"
	}
	return a.calDraft
}

func (a *App) calendarSyncConfig() prefs.CalendarSyncSettings {
	if raw, ok := a.State["calendarSync"]; ok {
		return prefs.ParseCalendarSync(raw)
	}
	return prefs.ParseCalendarSync(a.settings()["CalendarSync"])
}

func (a *App) saveCalendarSyncConfig(cfg prefs.CalendarSyncSettings) {
	cfg.Clamp()
	m := cfg.ToConfigMap()
	if a.State == nil {
		a.State = map[string]any{}
	}
	settings, _ := a.State["settings"].(map[string]any)
	if settings == nil {
		settings = map[string]any{}
		a.State["settings"] = settings
	}
	settings["CalendarSync"] = m
	a.command("setCalendarConfig", m)
	a.Refresh()
}

func (a *App) submitCalendarSource() {
	d := a.calendarDraft()
	if !prefs.ValidateCalendarSourceURL(d.sourceType, d.url) {
		a.pushToast(i18n.T("center.calendar.invalid_url"))
		return
	}
	name := strings.TrimSpace(d.name)
	if name == "" {
		name = d.sourceType
	}
	src := prefs.CalendarSource{
		Name:                   name,
		Type:                   d.sourceType,
		URL:                    strings.TrimSpace(d.url),
		Enabled:                true,
		ColorHex:               "#2563EB",
		RefreshIntervalMinutes: a.calendarSyncConfig().SyncIntervalMinutes,
		Username:               strings.TrimSpace(d.username),
		CredentialRef:          strings.TrimSpace(d.credentialRef),
	}
	src.Clamp()
	a.command("addCalendarSource", src.ToMap())
	d.name = ""
	d.url = ""
	d.username = ""
	d.credentialRef = ""
	a.pushToast(i18n.T("center.calendar.source_added"))
	a.Refresh()
}

func (a *App) calendarSyncBody(c *ui.Context, p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	cfg := a.calendarSyncConfig()

	y = leafHeading(c, p, i18n.T("center.calendar.title"), x, y, w)

	// Master & behavior toggles
	rows := []struct {
		key, title, detail string
		on                 bool
		toggle             func(*prefs.CalendarSyncSettings)
	}{
		{
			"CalendarSync.enabled",
			i18n.T("center.calendar.enabled"),
			i18n.T("center.calendar.enabled_desc"),
			cfg.Enabled,
			func(s *prefs.CalendarSyncSettings) { s.Enabled = !s.Enabled },
		},
		{
			"CalendarSync.todayOnly",
			i18n.T("center.calendar.today_only"),
			i18n.T("center.calendar.today_only_desc"),
			cfg.TodayOnly,
			func(s *prefs.CalendarSyncSettings) { s.TodayOnly = !s.TodayOnly },
		},
		{
			"CalendarSync.showTodos",
			i18n.T("center.calendar.show_todos"),
			i18n.T("center.calendar.show_todos_desc"),
			cfg.ShowTodos,
			func(s *prefs.CalendarSyncSettings) { s.ShowTodos = !s.ShowTodos },
		},
		{
			"CalendarSync.oneClickJoinEnabled",
			i18n.T("center.calendar.one_click_join"),
			i18n.T("center.calendar.one_click_join_desc"),
			cfg.OneClickJoinEnabled,
			func(s *prefs.CalendarSyncSettings) { s.OneClickJoinEnabled = !s.OneClickJoinEnabled },
		},
	}

	card60(c, &t, x, y, w, float32(len(rows))*settingToggleH, themes.RadiusCard60)
	for i, row := range rows {
		top := y + float32(i)*settingToggleH
		if i != 0 {
			settingSeparator(c, p, x+16, top, w-32)
		}
		fn := row.toggle
		settingToggleRow(c, p, row.key, row.title, row.detail, x+16, top, w-32, row.on, func() {
			next := a.calendarSyncConfig()
			fn(&next)
			a.saveCalendarSyncConfig(next)
		})
		a.markSettingControl(c, p, row.key, x, top, w, settingToggleH)
	}
	y += float32(len(rows))*settingToggleH + 14

	// Reminder lead time presets
	y = leafChoices(c, p, x, y, w, i18n.T("center.calendar.reminder_lead"), [][2]string{
		{"5 min", "5"},
		{"10 min", "10"},
		{"15 min", "15"},
		{"30 min", "30"},
	}, fmt.Sprintf("%d", cfg.ReminderLeadMinutes), func(v string) {
		next := a.calendarSyncConfig()
		switch v {
		case "5":
			next.ReminderLeadMinutes = 5
		case "15":
			next.ReminderLeadMinutes = 15
		case "30":
			next.ReminderLeadMinutes = 30
		default:
			next.ReminderLeadMinutes = 10
		}
		a.saveCalendarSyncConfig(next)
	})

	// Sync interval presets
	y = leafChoices(c, p, x, y, w, i18n.T("center.calendar.sync_interval"), [][2]string{
		{"15 min", "15"},
		{"30 min", "30"},
		{"60 min", "60"},
	}, fmt.Sprintf("%d", cfg.SyncIntervalMinutes), func(v string) {
		next := a.calendarSyncConfig()
		switch v {
		case "15":
			next.SyncIntervalMinutes = 15
		case "60":
			next.SyncIntervalMinutes = 60
		default:
			next.SyncIntervalMinutes = 30
		}
		a.saveCalendarSyncConfig(next)
	})

	// Sync Now action
	y = leafAction(c, p, x, y, w, i18n.T("center.calendar.sync_now_title"), i18n.T("center.calendar.sync_now_desc"), i18n.T("center.calendar.sync_now_btn"), func() {
		a.command("syncCalendarNow", nil)
		a.pushToast(i18n.T("center.calendar.syncing"))
	})

	// Add Calendar Source form
	d := a.calendarDraft()
	y = leafHeading(c, p, i18n.T("center.calendar.add_source"), x, y, w)
	y = leafChoices(c, p, x, y, w, i18n.T("center.calendar.source_type"), [][2]string{
		{"ICS URL", "IcsUrl"},
		{"CalDAV", "CalDav"},
		{i18n.T("center.calendar.local_ics"), "LocalIcsFile"},
	}, d.sourceType, func(v string) {
		d.sourceType = v
		a.Refresh()
	})

	formH := float32(168)
	if d.sourceType == "CalDav" {
		formH = 264
	}
	card60(c, &t, x, y, w, formH, themes.RadiusCard60)
	c.Key("cal-src-name")
	ui.TextInput(c, &d.name).Absolute().Left(x + 16).Top(y + 14).Width(w - 32).Height(38).
		Placeholder(i18n.T("center.calendar.name_placeholder"))
	c.Key("cal-src-url")
	ui.TextInput(c, &d.url).Absolute().Left(x + 16).Top(y + 62).Width(w - 32).Height(38).
		Placeholder(i18n.T("center.calendar.url_placeholder"))

	btnY := y + 114
	if d.sourceType == "CalDav" {
		c.Key("cal-src-user")
		ui.TextInput(c, &d.username).Absolute().Left(x + 16).Top(y + 110).Width(w - 32).Height(38).
			Placeholder(i18n.T("center.calendar.username_placeholder"))
		c.Key("cal-src-cred")
		ui.TextInput(c, &d.credentialRef).Absolute().Left(x + 16).Top(y + 158).Width(w - 32).Height(38).
			Placeholder(i18n.T("center.calendar.cred_placeholder"))
		btnY = y + 210
	}
	c.Key("cal-src-submit")
	Button60(c, &t, "cal-src-submit", x+w-158, btnY, 142, 36, i18n.T("center.calendar.add_btn"), "", 0, true, a.submitCalendarSource).
		Label(i18n.T("center.calendar.add_btn"))
	y += formH + 16

	// Configured sources list
	if len(cfg.Sources) > 0 {
		y = leafHeading(c, p, i18n.T("center.calendar.sources_heading"), x, y, w)
		for _, src := range cfg.Sources {
			sid := src.ID
			enabled := src.Enabled
			card60(c, &t, x, y, w, 74, themes.RadiusCard60)
			label60(c, src.Name, x+16, y+14, 14, t.text, 600, w-220)
			label60(c, src.Type+" · "+src.URL, x+16, y+40, 12, t.secondary, 400, w-220)
			toggleLabel := i18n.T("center.common.disable")
			if !enabled {
				toggleLabel = i18n.T("center.common.enable")
			}
			c.Key("cal-src-toggle-" + sid)
			Button60(c, &t, "cal-src-toggle-"+sid, x+w-196, y+19, 86, 34, toggleLabel, "", 1, a.Connected, func() {
				a.command("setCalendarSourceEnabled", map[string]any{"id": sid, "enabled": !enabled})
			}).Label(toggleLabel)
			c.Key("cal-src-remove-" + sid)
			Button60(c, &t, "cal-src-remove-"+sid, x+w-102, y+19, 86, 34, i18n.T("center.common.remove"), "", 1, a.Connected, func() {
				a.command("removeCalendarSource", map[string]any{"id": sid})
			}).Label(i18n.T("center.common.remove"))
			y += 84
		}
	}

	return y + 8
}
