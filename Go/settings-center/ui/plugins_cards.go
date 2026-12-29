package ui

import (
	"dotisle/settings/i18n"
	"fmt"

	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
)

type pluginCardView struct {
	PluginID   string
	PluginName string
	Version    string
	Title      string
	Subtitle   string
	Value      string
	Detail     string
}

type pluginCardDiagView struct {
	PluginID string
	Code     string
	Message  string
}

type pluginCardsSnapshotView struct {
	Enabled           bool
	Directory         string
	DiscoveredPlugins int
	ValidPlugins      int
	RejectedPlugins   int
	Cards             []pluginCardView
	Diagnostics       []pluginCardDiagView
}

func (a *App) pluginCardsConfig() prefs.PluginCardsSettings {
	raw, _ := a.settings()["PluginCards"].(map[string]any)
	return prefs.ParsePluginCardsFromMap(raw)
}

func (a *App) pluginCardsSnapshot() pluginCardsSnapshotView {
	cfg := a.pluginCardsConfig()
	out := pluginCardsSnapshotView{
		Enabled:   cfg.Enabled,
		Directory: cfg.Directory,
	}
	if a.State == nil {
		return out
	}
	raw, ok := a.State["pluginCards"].(map[string]any)
	if !ok || raw == nil {
		return out
	}
	if v, ok := raw["enabled"].(bool); ok {
		out.Enabled = v
	}
	if v, ok := raw["directory"].(string); ok && v != "" {
		out.Directory = v
	}
	if v, ok := raw["discoveredPlugins"].(float64); ok {
		out.DiscoveredPlugins = int(v)
	}
	if v, ok := raw["validPlugins"].(float64); ok {
		out.ValidPlugins = int(v)
	}
	if v, ok := raw["rejectedPlugins"].(float64); ok {
		out.RejectedPlugins = int(v)
	}
	if rawCards, ok := raw["cards"].([]any); ok {
		for _, entry := range rawCards {
			m, ok := entry.(map[string]any)
			if !ok {
				continue
			}
			out.Cards = append(out.Cards, pluginCardView{
				PluginID:   stateString(m, "", "pluginId"),
				PluginName: stateString(m, "", "pluginName"),
				Version:    stateString(m, "", "version"),
				Title:      stateString(m, "", "title"),
				Subtitle:   stateString(m, "", "subtitle"),
				Value:      stateString(m, "", "value"),
				Detail:     stateString(m, "", "detail"),
			})
		}
	}
	if rawDiags, ok := raw["diagnostics"].([]any); ok {
		for _, entry := range rawDiags {
			m, ok := entry.(map[string]any)
			if !ok {
				continue
			}
			out.Diagnostics = append(out.Diagnostics, pluginCardDiagView{
				PluginID: stateString(m, "", "pluginId"),
				Code:     stateString(m, "", "code"),
				Message:  stateString(m, "", "message"),
			})
		}
	}
	return out
}

func (a *App) savePluginCards(cfg prefs.PluginCardsSettings) {
	clean := prefs.SanitizePluginCards(cfg)
	a.pushNative("PluginCards", map[string]any{
		"enabled":           clean.Enabled,
		"directory":         clean.Directory,
		"maxCards":          clean.MaxCards,
		"refreshIntervalMs": clean.RefreshIntervalMs,
	})
}

// pluginCardsSection60 在「系统设置 → 扩展管理」与插件视图中渲染轻量插件卡片生态面板。
func (a *App) pluginCardsSection60(t *tokens60, x, y, w float32) float32 {
	cfg := a.pluginCardsConfig()
	snap := a.pluginCardsSnapshot()
	canWrite := a.Connected || a.onCommand != nil
	effectiveEnabled := snap.Enabled

	cursor := couiCategory60(t, tr(i18n.KeyUiPluginsCards7d87c253), x, y, w)

	const maxVisibleDiags = 5
	shownCards := len(snap.Cards)
	if shownCards > 6 {
		shownCards = 6
	}
	shownDiags := len(snap.Diagnostics)
	if shownDiags > maxVisibleDiags {
		shownDiags = maxVisibleDiags
	}
	cardH := float32(120)
	if shownCards == 0 {
		cardH += 36
	} else {
		cardH += float32(shownCards)*46 + 10
	}
	if shownDiags > 0 {
		cardH += 26 + float32(shownDiags)*22
		if len(snap.Diagnostics) > shownDiags {
			cardH += 20
		}
	}

	card60(t, x, cursor, w, cardH, themes.RadiusCard60)

	heading60(tr(i18n.KeyUiPluginsCardsDd3b863d), x+20, cursor+16, 15, t.text, w-210)
	label60(tr(i18n.KeyUiPluginsCardsEaf5c86c), x+20, cursor+38, 12, t.secondary, 400, w-210).Style(s.Overflow(s.Clip))

	// TODO(mygo 1.0): c.Key is gone: give an element its key with .Key(k), and keyed rows with ui.For
	Button60(t, tr(i18n.KeyUiPluginsCardsA65411e2), x+w-156, cursor+16, 86, 30, tr(i18n.KeyUiPluginsCards7b3a48e2), "", 1, canWrite, func() {
		a.command("pluginCardsRefresh", map[string]any{})
	}).Label(tr(i18n.KeyUiPluginsCardsA65411e2)).Style(s.Radius(15))
	toggle60(t, x+w-60, cursor+19, effectiveEnabled, func() {
		next := cfg
		next.Enabled = !effectiveEnabled
		a.savePluginCards(next)
	}).Disabled(!canWrite).Label(tr(i18n.KeyUiPluginsCards80a4e6ca))

	rowY := cursor + 66
	rule60(t, x+20, rowY, w-40)
	rowY += 10

	dirText := snap.Directory
	if dirText == "" {
		dirText = tr(i18n.KeyUiPluginsCards52d0b436)
	}
	summary := fmt.Sprintf(tr(i18n.KeyUiPluginsCards5283833c),
		dirText, snap.DiscoveredPlugins, snap.ValidPlugins, snap.RejectedPlugins)
	label60(summary, x+20, rowY, 12, t.secondary, 400, w-40).Style(s.Overflow(s.Clip))
	rowY += 26

	if shownCards == 0 {
		emptyHint := tr(i18n.KeyUiPluginsCards5f265f45)
		if !effectiveEnabled {
			emptyHint = tr(i18n.KeyUiPluginsCards38d57bfb)
		}
		label60(emptyHint, x+20, rowY+4, 12, t.secondary, 400, w-40).Style(s.Overflow(s.Clip))
		rowY += 34
	} else {
		for i := 0; i < shownCards; i++ {
			item := snap.Cards[i]
			title := item.Title
			if title == "" {
				title = item.PluginName
			}
			rightVal := item.Value
			if rightVal == "" {
				rightVal = "v" + item.Version
			}
			sub := item.Detail
			if sub == "" {
				sub = item.Subtitle
			}
			if sub == "" {
				sub = item.PluginID
			}
			label60(fmt.Sprintf("%s（%s）", title, item.PluginID), x+20, rowY+2, 13, t.text, 600, w-150).Style(s.Overflow(s.Clip))
			label60(rightVal, x+w-120, rowY+2, 12.5, t.blue, 600, 100).Style(s.Overflow(s.Clip))
			label60(sub, x+20, rowY+21, 11.5, t.secondary, 400, w-40).Style(s.Overflow(s.Clip))
			rowY += 46
		}
		rowY += 8
	}

	if shownDiags > 0 {
		rule60(t, x+20, rowY, w-40)
		rowY += 8
		label60(fmt.Sprintf(tr(i18n.KeyUiPluginsCardsB149b2c5), len(snap.Diagnostics)), x+20, rowY, 12, t.red, 600, w-40).Style(s.Overflow(s.Clip))
		rowY += 20
		for i := 0; i < shownDiags; i++ {
			d := snap.Diagnostics[i]
			label60(fmt.Sprintf("[%s] %s: %s", d.Code, d.PluginID, d.Message), x+20, rowY, 11.5, t.secondary, 400, w-40).Style(s.Overflow(s.Clip))
			rowY += 22
		}
		if len(snap.Diagnostics) > shownDiags {
			label60(fmt.Sprintf(tr(i18n.KeyUiPluginsCards09829df8), len(snap.Diagnostics)-shownDiags), x+20, rowY, 11.5, t.secondary, 400, w-40).Style(s.Overflow(s.Clip))
		}
	}

	return cursor + cardH
}
