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
		detail := fmt.Sprintf("%s · %s · %s", pol.Anchor, pol.Visibility, pol.SyncMode)

		toggleText := i18n.T("center.common.disable")
		if !pol.Enabled {
			toggleText = i18n.T("center.common.enable")
		}
		syncText := i18n.T("center.multimonitor.sync_independent")
		if pol.SyncMode == "Independent" {
			syncText = i18n.T("center.multimonitor.sync_mirror")
		}
		visText := i18n.T("center.multimonitor.vis_always")
		if pol.Visibility == "AlwaysShow" {
			visText = i18n.T("center.multimonitor.vis_hide_fs")
		}

		y = actionCard60(c, &t, x, y, w, mv.label, detail,
			cardButton60{
				key:     "mm-toggle-" + mv.id,
				text:    toggleText,
				kind:    1,
				enabled: a.Connected,
				minW:    86,
				onClick: func() {
					next := pol
					next.Enabled = !next.Enabled
					a.saveMonitorPolicy(next)
				},
			},
			cardButton60{
				key:     "mm-sync-" + mv.id,
				text:    syncText,
				kind:    1,
				enabled: a.Connected,
				minW:    120,
				onClick: func() {
					next := pol
					if next.SyncMode == "Independent" {
						next.SyncMode = "MirrorPrimary"
					} else {
						next.SyncMode = "Independent"
					}
					a.saveMonitorPolicy(next)
				},
			},
			cardButton60{
				key:     "mm-vis-" + mv.id,
				text:    visText,
				kind:    1,
				enabled: a.Connected,
				minW:    120,
				onClick: func() {
					next := pol
					if next.Visibility == "AlwaysShow" {
						next.Visibility = "HideOnFullscreen"
					} else {
						next.Visibility = "AlwaysShow"
					}
					a.saveMonitorPolicy(next)
				},
			},
		)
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

	y = actionCard60(c, &t, x, y, w,
		i18n.T("center.plugin_cards.subtitle"),
		i18n.T("center.plugin_cards.dir_hint"),
		cardButton60{
			key:     "plugin-cards-open-dir",
			text:    i18n.T("center.plugin_cards.open_dir"),
			kind:    1,
			enabled: true,
			minW:    112,
			onClick: func() {
				dir := filepath.Join(a.Data, "plugins")
				if err := a.openExternalTarget(dir); err != nil {
					a.pushToast(err.Error())
				}
			},
		},
		cardButton60{
			key:     "plugin-cards-reload",
			text:    i18n.T("center.plugin_cards.reload"),
			kind:    0,
			enabled: a.Connected,
			minW:    112,
			onClick: func() {
				a.command("reloadPlugins", nil)
			},
		},
	)

	list := a.mergedLightweightPlugins()
	for _, plug := range list {
		pid := plug.ID
		enabled := plug.Enabled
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
		btnLabel := i18n.T("center.common.disable")
		if !enabled {
			btnLabel = i18n.T("center.common.enable")
		}
		y = actionCard60(c, &t, x, y, w, title, detail,
			cardButton60{
				key:     "plugin-card-toggle-" + pid,
				text:    btnLabel,
				kind:    1,
				enabled: a.Connected,
				minW:    88,
				onClick: func() {
					a.command("setPluginEnabled", map[string]any{"pluginId": pid, "enabled": !enabled})
				},
			},
		)
	}

	return y + 8
}
