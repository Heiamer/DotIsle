// 6-Source IM Aggregator (WeChat, QQ, Discord, Telegram, DingTalk, Feishu),
// UIA body capture, Unread Inbox, and File Shelf settings panels wired end-to-end
// to Data/settings.json and Cpp/island-core Named Pipe IPC.
package ui

import (
	"fmt"

	"dotisle/settings/i18n"
	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

func (a *App) imAggregatorConfig() prefs.ImAggregatorSettings {
	return prefs.ParseImAggregator(a.settings()["ImAggregator"])
}

func (a *App) saveImAggregatorConfig(cfg prefs.ImAggregatorSettings) {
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
	settings["ImAggregator"] = m
	a.command("imAggregatorConfigure", m)
	a.Refresh()
}

func (a *App) imAggregatorBody(c *ui.Context, p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	cfg := a.imAggregatorConfig()

	y = leafHeading(c, p, i18n.T("center.im_agg.title"), x, y, w)

	rows := []struct {
		key, title, detail string
		on                 bool
		toggle             func(*prefs.ImAggregatorSettings)
	}{
		{
			"ImAggregator.enabled",
			i18n.T("center.im_agg.enabled"),
			i18n.T("center.im_agg.enabled_desc"),
			cfg.Enabled,
			func(s *prefs.ImAggregatorSettings) { s.Enabled = !s.Enabled },
		},
		{
			"ImAggregator.wechat",
			i18n.T("center.im_agg.wechat"),
			i18n.T("center.im_agg.wechat_desc"),
			cfg.Wechat,
			func(s *prefs.ImAggregatorSettings) { s.Wechat = !s.Wechat },
		},
		{
			"ImAggregator.qq",
			i18n.T("center.im_agg.qq"),
			i18n.T("center.im_agg.qq_desc"),
			cfg.QQ,
			func(s *prefs.ImAggregatorSettings) { s.QQ = !s.QQ },
		},
		{
			"ImAggregator.discord",
			i18n.T("center.im_agg.discord"),
			i18n.T("center.im_agg.discord_desc"),
			cfg.Discord,
			func(s *prefs.ImAggregatorSettings) { s.Discord = !s.Discord },
		},
		{
			"ImAggregator.telegram",
			i18n.T("center.im_agg.telegram"),
			i18n.T("center.im_agg.telegram_desc"),
			cfg.Telegram,
			func(s *prefs.ImAggregatorSettings) { s.Telegram = !s.Telegram },
		},
		{
			"ImAggregator.dingTalkEnabled",
			i18n.T("center.im_agg.dingtalk"),
			i18n.T("center.im_agg.dingtalk_desc"),
			cfg.DingTalkEnabled,
			func(s *prefs.ImAggregatorSettings) { s.DingTalkEnabled = !s.DingTalkEnabled },
		},
		{
			"ImAggregator.feishuEnabled",
			i18n.T("center.im_agg.feishu"),
			i18n.T("center.im_agg.feishu_desc"),
			cfg.FeishuEnabled,
			func(s *prefs.ImAggregatorSettings) { s.FeishuEnabled = !s.FeishuEnabled },
		},
		{
			"ImAggregator.uiaBodyCapture",
			i18n.T("center.im_agg.uia_body"),
			i18n.T("center.im_agg.uia_body_desc"),
			cfg.UiaBodyCapture,
			func(s *prefs.ImAggregatorSettings) { s.UiaBodyCapture = !s.UiaBodyCapture },
		},
		{
			"ImAggregator.privacyMode",
			i18n.T("center.im_agg.privacy_mode"),
			i18n.T("center.im_agg.privacy_mode_desc"),
			cfg.PrivacyMode,
			func(s *prefs.ImAggregatorSettings) { s.PrivacyMode = !s.PrivacyMode },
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
			next := a.imAggregatorConfig()
			fn(&next)
			a.saveImAggregatorConfig(next)
		})
		a.markSettingControl(c, p, row.key, x, top, w, settingToggleH)
	}
	y += float32(len(rows))*settingToggleH + 14

	y = leafChoices(c, p, x, y, w, i18n.T("center.im_agg.merge_window"), [][2]string{
		{"0s", "0"},
		{"5s", "5"},
		{"8s", "8"},
		{"15s", "15"},
	}, fmt.Sprintf("%d", cfg.MergeWindowSeconds), func(val string) {
		next := a.imAggregatorConfig()
		switch val {
		case "0":
			next.MergeWindowSeconds = 0
		case "5":
			next.MergeWindowSeconds = 5
		case "15":
			next.MergeWindowSeconds = 15
		default:
			next.MergeWindowSeconds = 8
		}
		a.saveImAggregatorConfig(next)
	})

	card60(c, &t, x, y, w, 70, themes.RadiusCard60)
	label60(c, i18n.T("center.im_agg.actions_title"), x+16, y+13, 14, t.text, 500, w-296)
	label60(c, i18n.T("center.im_agg.actions_desc"), x+16, y+39, 12, t.secondary, 400, w-296)
	c.Key("im-agg-mark-all-read")
	Button60(c, &t, "im-agg-mark-all-read", x+w-268, y+17, 124, 36, i18n.T("center.im_agg.mark_all_read"), "", 1, a.Connected, func() {
		a.command("imAggregatorMarkAllRead", nil)
	}).Label(i18n.T("center.im_agg.mark_all_read"))
	c.Key("im-agg-clear-read")
	Button60(c, &t, "im-agg-clear-read", x+w-136, y+17, 120, 36, i18n.T("center.im_agg.clear_read"), "", 1, a.Connected, func() {
		a.command("imAggregatorClearRead", nil)
	}).Label(i18n.T("center.im_agg.clear_read"))
	y += 84

	return y
}

func (a *App) fileShelfConfig() prefs.FileShelfSettings {
	return prefs.ParseFileShelf(a.settings()["FileShelf"])
}

func (a *App) saveFileShelfConfig(cfg prefs.FileShelfSettings) {
	cfg.ClearOnExit = !cfg.Persist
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
	settings["FileShelf"] = m
	a.command("setShelfConfig", m)
	a.Refresh()
}

func (a *App) fileShelfSettingsBody(c *ui.Context, p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	cfg := a.fileShelfConfig()

	y = leafHeading(c, p, i18n.T("center.file_shelf.title"), x, y, w)

	rows := []struct {
		key, title, detail string
		on                 bool
		toggle             func(*prefs.FileShelfSettings)
	}{
		{
			"FileShelf.enabled",
			i18n.T("center.file_shelf.enabled"),
			i18n.T("center.file_shelf.enabled_desc"),
			cfg.Enabled,
			func(s *prefs.FileShelfSettings) { s.Enabled = !s.Enabled },
		},
		{
			"FileShelf.showPreviewBadge",
			i18n.T("center.file_shelf.preview_badge"),
			i18n.T("center.file_shelf.preview_badge_desc"),
			cfg.ShowPreviewBadge,
			func(s *prefs.FileShelfSettings) { s.ShowPreviewBadge = !s.ShowPreviewBadge },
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
			next := a.fileShelfConfig()
			fn(&next)
			a.saveFileShelfConfig(next)
		})
		a.markSettingControl(c, p, row.key, x, top, w, settingToggleH)
	}
	y += float32(len(rows))*settingToggleH + 14

	y = leafChoices(c, p, x, y, w, i18n.T("center.file_shelf.transfer_mode"), [][2]string{
		{i18n.T("center.file_shelf.mode_copy"), "copy"},
		{i18n.T("center.file_shelf.mode_move"), "move"},
	}, cfg.Mode, func(val string) {
		next := a.fileShelfConfig()
		next.Mode = val
		a.saveFileShelfConfig(next)
	})
	return y
}
