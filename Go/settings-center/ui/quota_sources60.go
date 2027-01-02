package ui

import (
	"fmt"
	"math"
	"slices"
	"strings"

	"dotisle/settings/themes"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// quotaTools60 are the tools read from their own sign-in on this computer.
// hook names the tool whose sessions can report to the island.
var quotaTools60 = [...]struct{ id, name, hook string }{
	{"antigravity", "Antigravity", "gemini"},
	{"codex", "Codex", ""},
	{"claude", "Claude Code", "claude"},
	{"cursor", "Cursor", "cursor"},
	{"gemini", "Gemini CLI", "gemini"},
	{"copilot", "GitHub Copilot", ""},
	{"local-bridge", "本机聚合服务", ""},
}

func (a *App) quotaSourcesView60(t *tokens60, state, settings map[string]any, x, y, w float32) float32 {
	const gap = themes.CardGap60
	y = a.quotaAlerts60(t, settings, x, y, w) + gap
	y = SectionHeader60(t, "本机工具", "直接读取已登录的工具，不需要密钥。", x, y, w)
	y = a.quotaLocalTools60(t, state, settings, x, y, w) + gap
	if profiles := quotaList60(state, "profiles"); len(profiles) > 0 {
		y = SectionHeader60(t, "已添加的来源", "", x, y, w)
		y = a.quotaProfiles60(t, state, profiles, x, y, w) + gap
	}
	return a.quotaCatalog60(t, state, x, y, w)
}

func (a *App) quotaAlerts60(t *tokens60, settings map[string]any, x, y, w float32) float32 {
	const pad, rowH = themes.CardPad60, themes.RowHeight56
	card60(t, x, y, w, 3*rowH, themes.RadiusCard60)
	on := settings["enabled"] == true
	y = SettingRow60(t, x+pad, y, w-2*pad, "读取额度", "关闭后不再读取任何来源，也不会提醒。", true, func(rx, ry, rh float32) {
		toggle60(t, rx-36, ry+(rh-24)/2, on, func() { a.sendQuotaConfig60(settings, map[string]any{"enabled": !on}) }).Label("AI 额度监控").Disabled(!a.Connected)
	})
	for i, row := range []struct {
		title, key string
		fallback   float64
	}{{"5 小时额度提醒", "fiveHour", 20}, {"每周额度提醒", "weekly", 10}} {
		value := row.fallback
		if v, ok := stateFloat(settings, row.key); ok {
			value = v
		}
		percent := int(math.Round(value))
		y = SettingRow60(t, x+pad, y, w-2*pad, row.title, fmt.Sprintf("剩余不足 %d%% 时提醒。", percent), i == 0, func(rx, ry, rh float32) {
			step := func(left float32, label, sign string, next int) {
				Button60(t, label+row.title, left, ry+(rh-30)/2, 32, 30, sign, "", ButtonKindSecondary, a.Connected && next >= 5 && next <= 95, func() {
					a.sendQuotaConfig60(settings, map[string]any{row.key: next})
				}).Label(label + row.title)
			}
			step(rx-120, "降低", "−", percent-5)
			centered60(fmt.Sprintf("%d%%", percent), rx-88, ry, 56, rh, 13, t.text, 500)
			step(rx-32, "提高", "+", percent+5)
		})
	}
	return y
}

func (a *App) quotaLocalTools60(t *tokens60, state, settings map[string]any, x, y, w float32) float32 {
	const pad, rowH = themes.CardPad60, float32(60)
	detected, _ := state["detectedTools"].(map[string]any)
	sessions, _ := a.State["aiSessions"].(map[string]any)
	hooks, _ := sessions["hookStatus"].(map[string]any)
	tools := quotaLocalToggleList(state)
	card60(t, x, y, w, rowH*float32(len(tools)), themes.RadiusCard60)
	for i, tool := range tools {
		if i > 0 {
			rule60(t, x+pad+40, y, w-2*pad-40)
		}
		name, hook := quotaAgentDisplayName60(tool), ""
		for _, known := range quotaTools60 {
			if known.id == tool.ID {
				hook = known.hook
			}
		}
		on := settings["enabled"] == true && settings[tool.LocalSettingKey] == true
		info, _ := detected[tool.ID].(map[string]any)
		detail, ink := "没有找到，请先安装并登录", t.secondary
		if tool.ID == "local-bridge" {
			detail = "自动拉取本机环回接口（默认 127.0.0.1:6736/v1/limits），并支持 POST 127.0.0.1:19876/quota 推送"
		} else if info["installed"] == true {
			detail = "已安装，打开右侧开关即可读取"
		}
		if on {
			detail = boolText(state["pending"] == true, "正在读取…", "已开启，等待第一次读取")
			for _, reading := range quotaReadings60(state) {
				if stateString(reading, "", "provider") != tool.ID {
					continue
				}
				if status := stateString(reading, "", "status"); quotaNeedsAuth60(status) {
					detail, ink = status, t.red
				} else if len(quotaLines60(reading, settings)) > 0 {
					detail, ink = "读取正常", t.green
				} else if status != "" {
					detail = status
				}
			}
		}
		quotaLogo(t.dark, x+pad, y+17, 26, tool.ID)
		right := x + w - pad - 40
		toggle60(t, right, y+18, on, func() {
			a.sendQuotaConfig60(settings, map[string]any{"enabled": true, tool.LocalSettingKey: !on})
		}).Label("读取 " + name).Disabled(!a.Connected)
		place := func(key, text, tip string, kind int, enabled bool, run func()) {
			width := buttonW60(text, "")
			right -= width + themes.SpaceSM60
			Button60(t, key+" "+name, right, y+15, width, 30, text, "", kind, enabled, run).Label(key + " " + name).Tooltip(tip)
		}
		if on {
			place("重新读取", "重新读取", "", ButtonKindSecondary, a.Connected && state["pending"] != true, func() {
				a.command("aiQuotaRefresh", map[string]any{"provider": tool.ID})
			})
		}
		if hook != "" {
			if hooks[hook] == true {
				place("重新接入会话", "会话已接入", "点击可重新写入工具的 Hook 配置", ButtonKindText, a.Connected, func() {
					a.command("aiSessionInstallHook", map[string]any{"tool": hook})
				})
			} else {
				place("接入会话", "接入会话", "在工具的配置中写入 Hook，之后可在灵动岛审批它的操作", ButtonKindSecondary, a.Connected, func() {
					a.command("aiSessionInstallHook", map[string]any{"tool": hook})
				})
			}
		}
		textW := right - (x + pad + 40) - 12
		label60(name, x+pad+40, y+11, 14, t.text, 500, textW)
		label60(detail, x+pad+40, y+33, 12, ink, 400, textW).Tooltip(detail)
		y += rowH
	}
	return y
}

func (a *App) quotaProfiles60(t *tokens60, state map[string]any, profiles []map[string]any, x, y, w float32) float32 {
	const pad, rowH = themes.CardPad60, float32(60)
	card60(t, x, y, w, rowH*float32(len(profiles)), themes.RadiusCard60)
	for i, profile := range profiles {
		if i > 0 {
			rule60(t, x+pad+40, y, w-2*pad-40)
		}
		id, provider, agent := stateString(profile, "", "id"), stateString(profile, "", "provider"), stateString(profile, "", "agent")
		cap, _ := quotaCatalogCap(state, provider)
		title := stateString(profile, cap.Name, "name")
		quotaLogo(t.dark, x+pad, y+17, 26, provider)
		label60(title, x+pad+40, y+11, 14, t.text, 500, w-2*pad-40-190)
		label60(boolText(agent == "", "定时读取，不上岛", quotaAgentName(agent)+" 启动时上岛"), x+pad+40, y+33, 12, t.secondary, 400, w-2*pad-40-190)
		Button60(t, "quota-trigger-"+id, x+w-pad-176, y+15, 88, 30, "上岛方式", "", ButtonKindSecondary, a.Connected, func() {
			a.quotaSources = quotaSourcePanel{open: true, direct: true, editingTrigger: id, trigger: agent, title: title,
				editingProvider: provider, suggestedAgent: cap.SuggestedAgent, triggerPage: quotaAgentPage(agent)}
		}).Label("上岛方式 " + title)
		sure := a.quotaRemove60 == id
		Button60(t, "quota-remove-"+id, x+w-pad-80, y+15, 80, 30, boolText(sure, "确认移除", "移除"), "", boolKind(sure), a.Connected, func() {
			if !sure {
				a.quotaRemove60 = id
				return
			}
			a.quotaRemove60 = ""
			a.command("aiQuotaSourceRemove", map[string]any{"id": id})
		}).Label("移除来源 " + title)
		y += rowH
	}
	return y
}

func quotaNeeds60(cap quotaProviderCap) string {
	switch cap.AuthKind {
	case "browser":
		return "在官网登录"
	case "cloud-ak":
		return "需要云访问密钥"
	case "script":
		return "自己写脚本读取"
	}
	if cap.Mode == "relay" {
		return "需要地址和密钥"
	}
	return "需要 API 密钥"
}

// quotaCatalog60 offers only what can be added; the rest is named below it.
func (a *App) quotaCatalog60(t *tokens60, state map[string]any, x, y, w float32) float32 {
	const gap, tileH, searchW float32 = 10, 60, 220
	heading60("添加其他来源", x, y+6, themes.TypeSectionTitle60.Size, t.text, w-searchW-20)
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+w-searchW), style.Top(y), style.Width(searchW), style.Height(34), style.Radius(themes.RadiusControl60), style.Background(Col(t.surface)), style.BorderWidth(1), hairline60(t)).Children(func() {
		icon60("search", 10, 9, 15, t.muted).IgnoreInput(true)
		text := a.namedStringSignal("quota-search", a.quotaSearch60)
		ui.Effect(func() {
			if v := text.Get(); v != a.quotaSearch60 {
				a.quotaSearch60 = v
				a.requestRebuild()
			}
		})
		ui.TextInputBase(text).Placeholder("搜索来源").Style(style.Position(style.Absolute), style.Left(32), style.Top(7), style.Width(searchW-42), style.Height(18), style.FixedLineHeight(18),
			style.Font(UIFont), style.FontSize(12.5), style.TextColor(Col(t.text)), style.Background(style.Transparent), style.BorderWidth(0)).Label("搜索 AI 额度来源")
	})
	y += 46

	query := strings.ToLower(strings.TrimSpace(a.quotaSearch60))
	var ready []quotaProviderCap
	var later []string
	for _, entry := range quotaList60(state, "catalog") {
		cap := parseQuotaProviderCap(entry)
		if cap.SupportsLocalToggle || query != "" && !strings.Contains(strings.ToLower(cap.Name+" "+cap.ID), query) {
			continue
		}
		if cap.SamplerImplemented {
			ready = append(ready, cap)
		} else {
			later = append(later, cap.Name)
		}
	}
	cols := max(1, int((w+gap)/(230+gap)))
	tileW := (w - gap*float32(cols-1)) / float32(cols)
	for row := range slices.Chunk(ready, cols) {
		for i, cap := range row {
			tile := ui.ButtonBase().Key("quota-add-"+cap.ID).Label("添加 "+cap.Name).Style(style.Position(style.Absolute), style.Left(x+float32(i)*(tileW+gap)), style.Top(y), style.Width(tileW), style.Height(tileH),
				style.Radius(themes.RadiusCard60), style.Background(Col(t.surface)), style.BorderWidth(1), hairline60(t), style.Hover(style.Background(hoverFill60(t))), style.Cursor(style.CursorPointer))
			tile.Disabled(!a.Connected).OnClick(wrapClick(func() {
				a.quotaSources = quotaSourcePanel{open: true, direct: true, selected: cap.ID, mode: cap.Mode, title: cap.Name}
			}))
			tile.Children(func() {
				quotaLogo(t.dark, 14, 17, 26, cap.ID)
				label60(cap.Name, 52, 11, 13.5, t.text, 500, tileW-64).IgnoreInput(true)
				label60(quotaNeeds60(cap), 52, 33, 12, t.secondary, 400, tileW-64).IgnoreInput(true)
			})
		}
		y += tileH + gap
	}
	if len(ready)+len(later) == 0 {
		centered60("没有找到这个来源", x, y+20, w, 24, 13.5, t.secondary, 400)
		y += 64
	}
	if len(later) > 0 {
		text := "暂不支持读取：" + strings.Join(later, "、")
		lines := float32(math.Ceil(float64(textWidth60(text, 12) / max(1, w-8))))
		ui.Text(text).Style(style.Position(style.Absolute), style.Left(x), style.Top(y+8), style.Width(w), style.Font(UIFont), style.FontSize(12), style.FixedLineHeight(20), style.TextColor(Col(t.muted)))
		y += 16 + lines*20
	}
	return y
}
