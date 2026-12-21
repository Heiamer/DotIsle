// AI Session Monitor panel wired end-to-end to settings.json ("AiSessionMonitor")
// and Cpp/island-core Named Pipe IPC (aiSessionConfigure, aiSessionRefresh,
// aiSessionAck, aiSessionDismiss, aiSessionApprovalDecision, aiSessionFocusWindow).
package ui

import (
	"fmt"
	"strings"

	"dotisle/settings/i18n"
	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

func (a *App) aiSessionConfig() prefs.AiSessionMonitorSettings {
	return prefs.ParseAiSessionMonitor(a.settings()["AiSessionMonitor"])
}

func (a *App) saveAiSessionConfig(cfg prefs.AiSessionMonitorSettings) {
	cfg.Clamp()
	m := cfg.ToMap()
	if a.State == nil {
		a.State = map[string]any{}
	}
	settings, _ := a.State["settings"].(map[string]any)
	if settings == nil {
		settings = map[string]any{}
		a.State["settings"] = settings
	}
	settings["AiSessionMonitor"] = m
	a.command("aiSessionConfigure", m)
	a.Refresh()
}

func (a *App) liveAiSessions() []map[string]any {
	if a.State == nil {
		return []map[string]any{}
	}
	var raw []any
	switch v := a.State["aiSessions"].(type) {
	case map[string]any:
		raw, _ = v["sessions"].([]any)
	case []any:
		raw = v
	default:
		if m, ok := a.State["aiSessionState"].(map[string]any); ok {
			raw, _ = m["sessions"].([]any)
		}
	}
	out := make([]map[string]any, 0, len(raw))
	for _, item := range raw {
		if m, ok := item.(map[string]any); ok {
			out = append(out, m)
		}
	}
	return out
}

func (a *App) aiSessionMonitorBody(c *ui.Context, p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	cfg := a.aiSessionConfig()

	y = leafHeading(c, p, i18n.T("center.ai_session.title"), x, y, w)

	// Toggle card: master + agents + interactive approvals
	rows := []struct {
		key, title, detail string
		on                 bool
		toggle             func(*prefs.AiSessionMonitorSettings)
	}{
		{
			"AiSessionMonitor.enabled",
			i18n.T("center.ai_session.enabled"),
			i18n.T("center.ai_session.enabled_desc"),
			cfg.Enabled,
			func(s *prefs.AiSessionMonitorSettings) { s.Enabled = !s.Enabled },
		},
		{
			"AiSessionMonitor.claudeCode",
			i18n.T("center.ai_session.claude_code"),
			i18n.T("center.ai_session.claude_code_desc"),
			cfg.ClaudeCode,
			func(s *prefs.AiSessionMonitorSettings) { s.ClaudeCode = !s.ClaudeCode },
		},
		{
			"AiSessionMonitor.codex",
			i18n.T("center.ai_session.codex"),
			i18n.T("center.ai_session.codex_desc"),
			cfg.Codex,
			func(s *prefs.AiSessionMonitorSettings) { s.Codex = !s.Codex },
		},
		{
			"AiSessionMonitor.geminiCli",
			i18n.T("center.ai_session.gemini_cli"),
			i18n.T("center.ai_session.gemini_cli_desc"),
			cfg.GeminiCli,
			func(s *prefs.AiSessionMonitorSettings) { s.GeminiCli = !s.GeminiCli },
		},
		{
			"AiSessionMonitor.watchDirectoryEnabled",
			i18n.T("center.ai_session.watch_dir"),
			i18n.T("center.ai_session.watch_dir_desc"),
			cfg.WatchDirectoryEnabled,
			func(s *prefs.AiSessionMonitorSettings) { s.WatchDirectoryEnabled = !s.WatchDirectoryEnabled },
		},
		{
			"AiSessionMonitor.notifyAwaitingApproval",
			i18n.T("center.ai_session.notify_approval"),
			i18n.T("center.ai_session.notify_approval_desc"),
			cfg.NotifyAwaitingApproval,
			func(s *prefs.AiSessionMonitorSettings) { s.NotifyAwaitingApproval = !s.NotifyAwaitingApproval },
		},
		{
			"AiSessionMonitor.notifyCompleted",
			i18n.T("center.ai_session.notify_completed"),
			i18n.T("center.ai_session.notify_completed_desc"),
			cfg.NotifyCompleted,
			func(s *prefs.AiSessionMonitorSettings) { s.NotifyCompleted = !s.NotifyCompleted },
		},
		{
			"AiSessionMonitor.notifyFailed",
			i18n.T("center.ai_session.notify_failed"),
			i18n.T("center.ai_session.notify_failed_desc"),
			cfg.NotifyFailed,
			func(s *prefs.AiSessionMonitorSettings) { s.NotifyFailed = !s.NotifyFailed },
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
			next := a.aiSessionConfig()
			fn(&next)
			a.saveAiSessionConfig(next)
		})
		a.markSettingControl(c, p, row.key, x, top, w, settingToggleH)
	}
	y += float32(len(rows))*settingToggleH + 14

	// Auto-hide completed timeout choices
	autoHideCurrent := fmt.Sprintf("%d", cfg.AutoHideCompletedSeconds)
	y = leafChoices(c, p, x, y, w, i18n.T("center.ai_session.auto_hide"), [][2]string{
		{i18n.T("center.ai_session.auto_hide_never"), "0"},
		{"60s", "60"},
		{"300s", "300"},
		{"900s", "900"},
	}, autoHideCurrent, func(val string) {
		next := a.aiSessionConfig()
		switch val {
		case "0":
			next.AutoHideCompletedSeconds = 0
		case "60":
			next.AutoHideCompletedSeconds = 60
		case "900":
			next.AutoHideCompletedSeconds = 900
		default:
			next.AutoHideCompletedSeconds = 300
		}
		a.saveAiSessionConfig(next)
	})

	// Quick actions: Refresh & Mark All Read
	card60(c, &t, x, y, w, 70, themes.RadiusCard60)
	sessions := a.liveAiSessions()
	summary := fmt.Sprintf(i18n.T("center.ai_session.live_count"), len(sessions))
	label60(c, i18n.T("center.ai_session.live_title"), x+16, y+13, 14, t.text, 500, w-296)
	label60(c, summary, x+16, y+39, 12, t.secondary, 400, w-296)
	c.Key("ai-session-ack-all")
	Button60(c, &t, "ai-session-ack-all", x+w-268, y+17, 124, 36, i18n.T("center.ai_session.ack_all"), "", 1, a.Connected, func() {
		a.command("aiSessionAck", map[string]any{"all": true})
	}).Label(i18n.T("center.ai_session.ack_all"))
	c.Key("ai-session-refresh")
	Button60(c, &t, "ai-session-refresh", x+w-136, y+17, 120, 36, i18n.T("center.ai_session.refresh"), "", 0, a.Connected, func() {
		a.command("aiSessionRefresh", nil)
	}).Label(i18n.T("center.ai_session.refresh"))
	y += 84

	// Render live sessions with approval & jump-to-IDE actions
	for _, sess := range sessions {
		id := stateString(sess, "", "id")
		if id == "" {
			continue
		}
		title := stateString(sess, id, "title")
		provider := stateString(sess, "", "provider")
		workspace := stateString(sess, "", "workspace")
		status := strings.ToLower(stateString(sess, "running", "status"))
		approvalID := stateString(sess, "", "approvalId")
		meta := strings.TrimSpace(provider + " · " + workspace)
		if meta == "·" {
			meta = status
		}
		rowH := float32(82)
		if status == "awaiting_approval" {
			rowH = 114
		}
		card60(c, &t, x, y, w, rowH, themes.RadiusCard60)
		label60(c, title, x+16, y+14, 14, t.text, 600, w-250)
		label60(c, meta+" · "+status, x+16, y+40, 12, t.secondary, 400, w-250)

		sid := id
		c.Key("ai-session-focus-" + sid)
		Button60(c, &t, "ai-session-focus-"+sid, x+w-226, y+18, 124, 34, i18n.T("center.ai_session.focus_window"), "", 1, a.Connected, func() {
			a.command("aiSessionFocusWindow", map[string]any{"sessionId": sid})
		}).Label(i18n.T("center.ai_session.focus_window"))
		c.Key("ai-session-dismiss-" + sid)
		Button60(c, &t, "ai-session-dismiss-"+sid, x+w-94, y+18, 78, 34, i18n.T("center.ai_session.dismiss"), "", 1, a.Connected, func() {
			a.command("aiSessionDismiss", map[string]any{"sessionId": sid})
		}).Label(i18n.T("center.ai_session.dismiss"))

		if status == "awaiting_approval" {
			aid := approvalID
			c.Key("ai-session-approve-" + sid)
			Button60(c, &t, "ai-session-approve-"+sid, x+16, y+68, 110, 34, i18n.T("center.ai_session.approve"), "", 0, a.Connected, func() {
				a.command("aiSessionApprovalDecision", map[string]any{
					"sessionId":  sid,
					"approvalId": aid,
					"decision":   "approve",
				})
			}).Label(i18n.T("center.ai_session.approve"))
			c.Key("ai-session-reject-" + sid)
			Button60(c, &t, "ai-session-reject-"+sid, x+134, y+68, 110, 34, i18n.T("center.ai_session.reject"), "", 1, a.Connected, func() {
				a.command("aiSessionApprovalDecision", map[string]any{
					"sessionId":  sid,
					"approvalId": aid,
					"decision":   "reject",
				})
			}).Label(i18n.T("center.ai_session.reject"))
		}
		y += rowH + 10
	}

	return y + 8
}
