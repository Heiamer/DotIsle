// Multi-Monitor Independent Island & Lightweight Plugin Cards management panels,
// wired end-to-end to settings.json ("multiMonitor", "plugins") and Cpp/island-core
// Named Pipe IPC (getMultiMonitorState, setMultiMonitorConfig, setMonitorPolicy,
// reloadPlugins, setPluginEnabled).
package ui

import (
	"fmt"
	"path/filepath"
	"strings"

	"dotisle/settings/i18n"
	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

func (a *App) multiMonitorConfig() prefs.MultiMonitorSettings {
	if raw, ok := a.State["multiMonitor"]; ok {
		return prefs.ParseMultiMonitor(raw)
	}
	return prefs.ParseMultiMonitor(a.settings()["multiMonitor"])
}

func (a *App) saveMultiMonitorConfig(cfg prefs.MultiMonitorSettings) {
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
	settings["multiMonitor"] = m
	a.command("setMultiMonitorConfig", m)
	a.Refresh()
}

func (a *App) saveMonitorPolicy(pol prefs.MonitorIslandPolicy) {
	pol.Clamp()
	a.command("setMonitorPolicy", pol.ToMap())
	a.Refresh()
}

func (a *App) multiMonitorBody(c *ui.Context, p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	cfg := a.multiMonitorConfig()

	y = leafHeading(c, p, i18n.T("center.multimonitor.title"), x, y, w)

	modeY := y
	y = leafChoices(c, p, x, y, w, i18n.T("center.multimonitor.mode"), [][2]string{
		{i18n.T("center.multimonitor.mode_primary"), "PrimaryOnly"},
		{i18n.T("center.multimonitor.mode_cursor"), "FollowCursor"},
		{i18n.T("center.multimonitor.mode_independent"), "IndependentPerMonitor"},
	}, cfg.Mode, func(val string) {
		next := a.multiMonitorConfig()
		next.Mode = val
		a.saveMultiMonitorConfig(next)
	})
	a.markSettingControl(c, p, "multiMonitor.mode", x, modeY, w, 108)

	y = leafAction(c, p, x, y, w,
		i18n.T("center.multimonitor.topology_title"),
		i18n.T("center.multimonitor.topology_desc"),
		i18n.T("center.multimonitor.topology_btn"),
		func() {
			a.command("getMultiMonitorState", nil)
		},
	)

	// Per-monitor policies from live displays list (fallback to configured monitors)
	displays, _ := a.State["displays"].([]any)
	policyByID := map[string]prefs.MonitorIslandPolicy{}
	for _, m := range cfg.Monitors {
		policyByID[m.MonitorID] = m
	}

	type monView struct {
		id, label string
		policy    prefs.MonitorIslandPolicy
	}
	views := make([]monView, 0, len(displays))
	for _, raw := range displays {
		dm, ok := raw.(map[string]any)
		if !ok {
			continue
		}
		id := stateString(dm, "", "id")
		if id == "" {
			continue
		}
		lbl := stateString(dm, id, "label")
		pol, ok := policyByID[id]
		if !ok {
			pol = prefs.DefaultMonitorPolicy(id)
		}
		views = append(views, monView{id: id, label: lbl, policy: pol})
	}
	if len(views) == 0 {
		for _, pol := range cfg.Monitors {
			views = append(views, monView{id: pol.MonitorID, label: pol.MonitorID, policy: pol})
		}
	}

	for _, mv := range views {
		pol := mv.policy
		card60(c, &t, x, y, w, 118, themes.RadiusCard60)
		label60(c, mv.label, x+16, y+14, 14, t.text, 600, w-200)
		detail := fmt.Sprintf("%s · %s · %s", pol.Anchor, pol.Visibility, pol.SyncMode)
		label60(c, detail, x+16, y+38, 12, t.secondary, 400, w-200)

		toggleText := i18n.T("center.common.disable")
		if !pol.Enabled {
			toggleText = i18n.T("center.common.enable")
		}
		c.Key("mm-toggle-" + mv.id)
		Button60(c, &t, "mm-toggle-"+mv.id, x+w-102, y+16, 86, 34, toggleText, "", 1, a.Connected, func() {
			next := pol
			next.Enabled = !next.Enabled
			a.saveMonitorPolicy(next)
		}).Label(toggleText)

		syncText := i18n.T("center.multimonitor.sync_independent")
		if pol.SyncMode == "Independent" {
			syncText = i18n.T("center.multimonitor.sync_mirror")
		}
		c.Key("mm-sync-" + mv.id)
		Button60(c, &t, "mm-sync-"+mv.id, x+16, y+70, 176, 34, syncText, "", 1, a.Connected, func() {
			next := pol
			if next.SyncMode == "Independent" {
				next.SyncMode = "MirrorPrimary"
			} else {
				next.SyncMode = "Independent"
			}
			a.saveMonitorPolicy(next)
		}).Label(syncText)

		visText := i18n.T("center.multimonitor.vis_always")
		if pol.Visibility == "AlwaysShow" {
			visText = i18n.T("center.multimonitor.vis_hide_fs")
		}
		c.Key("mm-vis-" + mv.id)
		Button60(c, &t, "mm-vis-"+mv.id, x+202, y+70, 176, 34, visText, "", 1, a.Connected, func() {
			next := pol
			if next.Visibility == "AlwaysShow" {
				next.Visibility = "HideOnFullscreen"
			} else {
				next.Visibility = "AlwaysShow"
			}
			a.saveMonitorPolicy(next)
		}).Label(visText)

		y += 128
	}

	return y + 8
}

// mergedLightweightPlugins combines live island-core pluginCards snapshot with
// offline local discovery under <dataDir>/plugins/<id>/manifest.json.
func (a *App) mergedLightweightPlugins() []prefs.LocalPluginManifest {
	cfg := prefs.ParsePluginCardSettings(a.settings()["plugins"])
	byID := map[string]prefs.LocalPluginManifest{}
	order := []string{}

	if pc, ok := a.State["pluginCards"].(map[string]any); ok {
		if rawList, ok := pc["plugins"].([]any); ok {
			for _, item := range rawList {
				pm, ok := item.(map[string]any)
				if !ok {
					continue
				}
				id := stateString(pm, "", "id")
				if id == "" {
					continue
				}
				m := prefs.LocalPluginManifest{
					ID:          id,
					Name:        stateString(pm, id, "name"),
					Version:     stateString(pm, "0.1.0", "version"),
					Author:      stateString(pm, "", "author"),
					Description: stateString(pm, "", "description"),
					Enabled:     pm["enabled"] == true,
					Error:       stateString(pm, "", "error"),
				}
				byID[id] = m
				order = append(order, id)
			}
		}
	}

	for _, local := range prefs.DiscoverLocalPlugins(a.Data, cfg) {
		if _, exists := byID[local.ID]; !exists {
			byID[local.ID] = local
			order = append(order, local.ID)
		}
	}

	out := make([]prefs.LocalPluginManifest, 0, len(order))
	for _, id := range order {
		out = append(out, byID[id])
	}
	return out
}

func (a *App) lightweightPluginsSection(c *ui.Context, p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	y = leafHeading(c, p, i18n.T("center.plugin_cards.title"), x, y, w)

	card60(c, &t, x, y, w, 72, themes.RadiusCard60)
	label60(c, i18n.T("center.plugin_cards.subtitle"), x+16, y+13, 14, t.text, 500, w-296)
	label60(c, i18n.T("center.plugin_cards.dir_hint"), x+16, y+39, 12, t.secondary, 400, w-296)
	c.Key("plugin-cards-open-dir")
	Button60(c, &t, "plugin-cards-open-dir", x+w-268, y+18, 124, 36, i18n.T("center.plugin_cards.open_dir"), "", 1, true, func() {
		dir := filepath.Join(a.Data, "plugins")
		if err := a.openExternalTarget(dir); err != nil {
			a.pushToast(err.Error())
		}
	}).Label(i18n.T("center.plugin_cards.open_dir"))
	c.Key("plugin-cards-reload")
	Button60(c, &t, "plugin-cards-reload", x+w-136, y+18, 120, 36, i18n.T("center.plugin_cards.reload"), "", 0, a.Connected, func() {
		a.command("reloadPlugins", nil)
	}).Label(i18n.T("center.plugin_cards.reload"))
	y += 86

	list := a.mergedLightweightPlugins()
	for _, plug := range list {
		pid := plug.ID
		enabled := plug.Enabled
		card60(c, &t, x, y, w, 78, themes.RadiusCard60)
		title := plug.Name
		if plug.Version != "" {
			title += " · v" + plug.Version
		}
		detail := plug.Description
		if plug.Error != "" {
			detail = plug.Error
		} else if len(plug.Permissions) > 0 {
			detail = strings.Join(plug.Permissions, ", ")
		}
		label60(c, title, x+16, y+14, 14, t.text, 600, w-150)
		label60(c, detail, x+16, y+42, 12, t.secondary, 400, w-150)
		btnLabel := i18n.T("center.common.disable")
		if !enabled {
			btnLabel = i18n.T("center.common.enable")
		}
		c.Key("plugin-card-toggle-" + pid)
		Button60(c, &t, "plugin-card-toggle-"+pid, x+w-112, y+21, 96, 34, btnLabel, "", 1, a.Connected, func() {
			a.command("setPluginEnabled", map[string]any{"pluginId": pid, "enabled": !enabled})
		}).Label(btnLabel)
		y += 88
	}

	return y + 8
}
