package ui

import (
	"fmt"

	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

type pluginCardSummary struct {
	pluginID   string
	pluginName string
	title      string
	value      string
	detail     string
}

type pluginCardDiagnostic struct {
	pluginID string
	code     string
	message  string
}

type pluginCardsSnapshotView struct {
	enabled     bool
	directory   string
	validCount  int
	rejectCount int
	cards       []pluginCardSummary
	diagnostics []pluginCardDiagnostic
}

func parsePluginCardsSnapshot(state map[string]any, settings map[string]any) pluginCardsSnapshotView {
	cfg := prefs.ParsePluginCardsFromMap(settings)
	out := pluginCardsSnapshotView{
		enabled:   cfg.Enabled,
		directory: cfg.Directory,
	}
	raw, ok := state["pluginCards"].(map[string]any)
	if !ok {
		return out
	}
	if v, ok := raw["enabled"].(bool); ok {
		out.enabled = v
	}
	if d := stateString(raw, "", "directory"); d != "" {
		out.directory = d
	}
	if v, ok := stateFloat(raw, "validPlugins"); ok {
		out.validCount = int(v)
	}
	if v, ok := stateFloat(raw, "rejectedPlugins"); ok {
		out.rejectCount = int(v)
	}
	if list, ok := raw["cards"].([]any); ok {
		for _, item := range list {
			m, ok := item.(map[string]any)
			if !ok {
				continue
			}
			id := stateString(m, "", "pluginId")
			if id == "" {
				continue
			}
			out.cards = append(out.cards, pluginCardSummary{
				pluginID:   id,
				pluginName: stateString(m, id, "pluginName"),
				title:      stateString(m, id, "title"),
				value:      stateString(m, "", "value"),
				detail:     stateString(m, "", "detail"),
			})
		}
	}
	if list, ok := raw["diagnostics"].([]any); ok {
		for _, item := range list {
			m, ok := item.(map[string]any)
			if !ok {
				continue
			}
			out.diagnostics = append(out.diagnostics, pluginCardDiagnostic{
				pluginID: stateString(m, "", "pluginId"),
				code:     stateString(m, "", "code"),
				message:  stateString(m, "", "message"),
			})
		}
	}
	return out
}

func pluginCardsPayload(cfg prefs.PluginCardsSettings) map[string]any {
	clean := prefs.SanitizePluginCards(cfg)
	return map[string]any{
		"enabled":           clean.Enabled,
		"directory":         clean.Directory,
		"maxCards":          clean.MaxCards,
		"refreshIntervalMs": clean.RefreshIntervalMs,
	}
}

func (a *App) pluginCardsSection60(c *ui.Context, x, y, w float32) float32 {
	t := theme60(&a.Palette)
	lang := a.uiLang()
	cfg := prefs.ParsePluginCardsFromMap(a.settings())
	snap := parsePluginCardsSnapshot(a.State, a.settings())

	bodyH := float32(62)
	if !snap.enabled {
		bodyH = 44
	} else if len(snap.cards) > 0 {
		bodyH = float32(len(snap.cards)) * 48
	}
	diagH := float32(0)
	if len(snap.diagnostics) > 0 {
		diagH = 28 + float32(len(snap.diagnostics))*28
	}
	totalH := 118 + bodyH + diagH + 16
	card60(c, &t, x, y, w, totalH, themes.RadiusCard60)

	heading60(c, pr5Text(lang, "plugincards.title", "轻量插件卡片"), x+22, y+16, 15, t.text, w-210)
	label60(c, pr5Text(lang, "plugincards.subtitle", "以受限本地只读方式加载并校验插件 Manifest 与状态数据，异常插件自动隔离"), x+22, y+40, 12, t.secondary, 400, w-210)

	Button60(c, &t, "刷新轻量插件卡片", x+w-170, y+18, 86, 32, pr5Text(lang, "plugincards.refresh", "重新扫描"), "", 2, a.Connected || a.onCommand != nil, func() {
		a.command("pluginCardsRefresh", map[string]any{})
	})
	toggle60(c, &t, x+w-70, y+22, cfg.Enabled, func() {
		next := cfg
		next.Enabled = !cfg.Enabled
		a.pushNative("PluginCards", pluginCardsPayload(next))
	}).Label(pr5Text(lang, "plugincards.enabled", "启用轻量插件卡片"))

	curY := y + 68
	rule60(c, &t, x+22, curY, w-44)
	dirText := snap.directory
	if dirText == "" {
		dirText = pr5Text(lang, "plugincards.directory_default", "默认（数据目录/PluginCards）")
	}
	stats := fmt.Sprintf("%s: %d · %s: %d · %s: %d · %s: %s",
		pr5Text(lang, "plugincards.stats_loaded", "已加载卡片"), len(snap.cards),
		pr5Text(lang, "plugincards.stats_valid", "合法插件"), snap.validCount,
		pr5Text(lang, "plugincards.stats_rejected", "已隔离异常"), snap.rejectCount,
		pr5Text(lang, "plugincards.directory", "受限插件目录"), dirText,
	)
	label60(c, stats, x+22, curY+14, 12, t.secondary, 400, w-44)
	curY += 46
	rule60(c, &t, x+22, curY, w-44)

	if !snap.enabled {
		label60(c, pr5Text(lang, "plugincards.disabled_hint", "轻量插件卡片已关闭，不会扫描或渲染任何插件卡片"), x+22, curY+14, 12, t.muted, 400, w-44)
	} else if len(snap.cards) == 0 {
		label60(c, pr5Text(lang, "plugincards.empty", "当前没有生效的真实插件卡片（未安装有效插件或插件未上报活跃状态）"), x+22, curY+14, 12, t.muted, 400, w-44)
	} else {
		for i, card := range snap.cards {
			rowY := curY + float32(i)*48
			if i > 0 {
				rule60(c, &t, x+22, rowY, w-44)
			}
			line := card.title
			if card.value != "" {
				line += " · " + card.value
			}
			label60(c, line, x+22, rowY+8, 13, t.text, 600, w-44)
			sub := card.detail
			if sub == "" {
				sub = card.pluginName + " (" + card.pluginID + ")"
			}
			label60(c, sub, x+22, rowY+27, 11, t.secondary, 400, w-44)
		}
	}
	curY += bodyH

	if len(snap.diagnostics) > 0 {
		rule60(c, &t, x+22, curY, w-44)
		label60(c, pr5Text(lang, "plugincards.diagnostics_title", "插件校验诊断"), x+22, curY+8, 12, t.red, 600, w-44)
		curY += 28
		for _, diag := range snap.diagnostics {
			label60(c, fmt.Sprintf("[%s] %s: %s", diag.code, diag.pluginID, diag.message), x+22, curY+4, 11, t.red, 400, w-44)
			curY += 28
		}
	}
	return y + totalH + 16
}
