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

	ts := textScale(c)
	inputH := max(float32(38), LineHeight(14*ts)+14)
	inputPitch := inputH + 10
	btnH := max(float32(36), LineHeight(13*ts)+12)
	fieldCount := 2
	if d.sourceType == "CalDav" {
		fieldCount = 4
	}
	formH := float32(14) + float32(fieldCount)*inputPitch + 6 + btnH + 14
	card60(c, &t, x, y, w, formH, themes.RadiusCard60)
	input60(c, &t, "cal-src-name", &d.name, x+16, y+14, w-32, inputH, input60Options{
		placeholder: i18n.T("center.calendar.name_placeholder"),
		label:       i18n.T("center.calendar.name_placeholder"),
	})
	input60(c, &t, "cal-src-url", &d.url, x+16, y+14+inputPitch, w-32, inputH, input60Options{
		placeholder: i18n.T("center.calendar.url_placeholder"),
		label:       i18n.T("center.calendar.url_placeholder"),
	})

	if d.sourceType == "CalDav" {
		input60(c, &t, "cal-src-user", &d.username, x+16, y+14+2*inputPitch, w-32, inputH, input60Options{
			placeholder: i18n.T("center.calendar.username_placeholder"),
			label:       i18n.T("center.calendar.username_placeholder"),
		})
		input60(c, &t, "cal-src-cred", &d.credentialRef, x+16, y+14+3*inputPitch, w-32, inputH, input60Options{
			placeholder: i18n.T("center.calendar.cred_placeholder"),
			label:       i18n.T("center.calendar.cred_placeholder"),
			password:    true,
		})
	}
	btnY := y + 14 + float32(fieldCount)*inputPitch + 6
	addText := i18n.T("center.calendar.add_btn")
	addW := buttonWidth60(c, addText, 120, w-32)
	Button60(c.Key("cal-src-submit"), &t, "cal-src-submit", x+w-16-addW, btnY, addW, btnH, addText, "", 0, true, a.submitCalendarSource).
		Label(addText)
	y += formH + 16

	// Configured sources list
	if len(cfg.Sources) > 0 {
		y = leafHeading(c, p, i18n.T("center.calendar.sources_heading"), x, y, w)
		for _, src := range cfg.Sources {
			sid := src.ID
			enabled := src.Enabled
			toggleLabel := i18n.T("center.common.disable")
			if !enabled {
				toggleLabel = i18n.T("center.common.enable")
			}
			y = actionCard60(c, &t, x, y, w, src.Name, src.Type+" · "+src.URL,
				cardButton60{
					key:     "cal-src-toggle-" + sid,
					text:    toggleLabel,
					kind:    1,
					enabled: a.Connected,
					minW:    86,
					onClick: func() {
						a.command("setCalendarSourceEnabled", map[string]any{"id": sid, "enabled": !enabled})
					},
				},
				cardButton60{
					key:     "cal-src-remove-" + sid,
					text:    i18n.T("center.common.remove"),
					kind:    1,
					enabled: a.Connected,
					minW:    86,
					onClick: func() {
						a.command("removeCalendarSource", map[string]any{"id": sid})
					},
				},
			)
		}
	}

	return y + 8
}
