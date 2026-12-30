package ui

import (
	"context"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"time"

	"dotisle/settings/themes"
	"dotisle/settings/widgetdeck"
	"dotisle/settings/widgetstudio"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// widgetStudioUIState 维护「点屿组件工坊 (AI)」与「桌搭方案」页面的交互草稿与异步任务状态。
type widgetStudioUIState struct {
	loaded             bool
	provider           widgetstudio.ProviderConfig
	drafts             []widgetstudio.DraftRecord
	activeDraftID      string
	prompt             string
	specJSON           string
	targetSize         string
	busy               bool
	statusText         string
	statusIsErr        bool
	lastExport         string
	deckStatus         string
	deckIsErr          bool
	pendingReplaceDeck *widgetdeck.DeckFile
	replaceUndo        widgetdeck.ReplaceUndoSnapshot
}

func (a *App) widgetStudioState() *widgetStudioUIState {
	if a.widgetStudio == nil {
		a.widgetStudio = &widgetStudioUIState{targetSize: "medium"}
	}
	st := a.widgetStudio
	if !st.loaded {
		st.loaded = true
		ws := widgetstudio.NewStudioWorkspace(a.Data)
		st.provider = ws.LoadProvider()
		st.drafts = ws.LoadDrafts()
		if len(st.drafts) > 0 {
			st.activeDraftID = st.drafts[0].ID
			st.prompt = st.drafts[0].Prompt
			st.specJSON = st.drafts[0].SpecJSON
			if st.drafts[0].Size != "" {
				st.targetSize = st.drafts[0].Size
			}
		} else {
			tpls := widgetstudio.BuiltinTemplates()
			if len(tpls) > 0 {
				st.prompt = tpls[0].PromptHint
				st.specJSON = tpls[0].SpecJSON
				st.targetSize = tpls[0].DefaultSize
			}
		}
	}
	return st
}

// enableWidgetStudioAI 控制「点屿组件工坊 (AI)」是否对外启用；当前暂不启用，保留实现以便后续随时恢复。
const enableWidgetStudioAI = false

// widgetTopModeBar 渲染桌面小组件工作台顶部的模式切换栏与顶层速览触发按钮。
func (a *App) widgetTopModeBar(t *tokens60, x, y, w float32) float32 {
	tabs := []struct {
		idx   int
		key   string
		label string
	}{
		{0, "wm-library", "组件库"},
		{1, "wm-decks", "桌搭方案"},
	}
	if enableWidgetStudioAI {
		tabs = append(tabs, struct {
			idx   int
			key   string
			label string
		}{2, "wm-studio", "点屿组件工坊 (AI)"})
	}
	pad := float32(20)
	if w < 520 {
		pad = 12
	}
	cx := x + pad
	for _, item := range tabs {
		item := item
		tw := max(float32(76), textWidth60(item.label, 13)+20)
		tabItem60(t, item.key, item.key, item.label, cx, y+4, tw, 34, a.widgetModeTab == item.idx, func() {
			a.widgetModeTab = item.idx
			a.requestRebuild()
		})
		cx += tw + 6
	}
	peekLabel := "顶层速览小组件"
	peekW := float32(138)
	if w < 460 {
		peekLabel = "顶层速览"
		peekW = 88
	}
	peekX := max(cx+8, x+w-pad-peekW)
	if peekX+peekW > x+w-pad {
		peekW = max(72, x+w-pad-peekX)
	}
	Button60(t, "wm-quick-peek", peekX, y+6, peekW, 28, peekLabel, "", ButtonKindSecondary, a.Connected, func() {
		a.command("widgetPeekToggle", map[string]any{})
		a.pushToast("已切换桌面小组件顶层速览")
	})
	rule60(t, x, y+38, w)
	return y + 40
}

// widgetDeckPage 渲染「桌搭方案」页面：官方 4 套桌搭一键应用 + .dotisle-deck 导出/导入。
func (a *App) widgetDeckPage(t *tokens60, x, y, w float32) float32 {
	st := a.widgetStudioState()
	lx := x + 20
	lw := w - 40
	curY := y + 14

	// 顶部操作卡：导出当前桌搭 / 从 .dotisle-deck 文件导入 / 撤销最近替换
	topH := float32(92)
	if st.replaceUndo.Active {
		topH = 104
	}
	card60(t, lx, curY, lw, topH, 0)
	titleMaxW := max(float32(180), lw-320)
	heading60("桌搭方案管理（.dotisle-deck）", lx+18, curY+14, 16, t.text, titleMaxW)
	label60("支持一键套用精选布局，或导出/分享脱敏后的纯净桌搭文件（自动校验 SHA-256 完整性）", lx+18, curY+40, 12, t.secondary, 400, titleMaxW)
	if st.deckStatus != "" {
		col := t.blue
		if st.deckIsErr {
			col = t.red
		}
		statusW := lw - 36
		if st.replaceUndo.Active {
			statusW = max(140, lw-180)
		}
		label60(st.deckStatus, lx+18, curY+66, 11.5, col, 500, statusW)
	}
	Button60(t, "deck-export", lx+lw-290, curY+16, 134, 30, "导出当前桌搭", "", ButtonKindSecondary, a.widgetCount() > 0, func() {
		a.exportCurrentDeck()
	})
	Button60(t, "deck-import", lx+lw-148, curY+16, 130, 30, "导入桌搭文件", "", ButtonKindPrimary, a.Connected, func() {
		a.importDeckFromFile()
	})
	if st.replaceUndo.Active {
		Button60(t, "deck-undo-replace", lx+lw-148, curY+60, 130, 28, "撤销本次替换", "", ButtonKindSecondary, a.Connected, func() {
			a.undoLastDeckReplace()
		})
	}
	curY += topH + 14

	// 替换桌面二次确认条，防止误点清空当前桌搭
	if st.pendingReplaceDeck != nil {
		pending := *st.pendingReplaceDeck
		card60(t, lx, curY, lw, 64, 0)
		msg := fmt.Sprintf("确认用「%s」替换当前桌面上的 %d 个组件？（替换后仍支持一键撤销还原）", pending.Name, a.widgetCount())
		label60(msg, lx+18, curY+22, 12.5, t.text, 500, max(160, lw-240))
		Button60(t, "deck-replace-confirm", lx+lw-206, curY+16, 98, 32, "确认替换", "", ButtonKindPrimary, a.Connected, func() {
			st.pendingReplaceDeck = nil
			a.applyWidgetDeck(pending, true)
		})
		Button60(t, "deck-replace-cancel", lx+lw-100, curY+16, 82, 32, "取消", "", ButtonKindSecondary, true, func() {
			st.pendingReplaceDeck = nil
			a.requestRebuild()
		})
		curY += 78
	}

	// 官方精选 4 套桌搭（2 列卡片网格）
	heading60("官方精选桌搭", lx, curY, 15, t.text, lw)
	curY += 28
	presets := widgetdeck.BuiltinDeckPresets()
	cols := 2
	if lw < 680 {
		cols = 1
	}
	gap := float32(14)
	cardW := (lw - gap*float32(cols-1)) / float32(cols)
	const cardH float32 = 166

	for i, deck := range presets {
		deck := deck
		col := i % cols
		row := i / cols
		cx := lx + float32(col)*(cardW+gap)
		cy := curY + float32(row)*(cardH+gap)
		card60(t, cx, cy, cardW, cardH, 0)
		heading60(deck.Name, cx+18, cy+16, 15, t.text, cardW-120)
		chip60(t, fmt.Sprintf("%d 款组件", len(deck.Widgets)), cx+cardW-96, cy+15, 78, 22, t.blue, true)
		label60(deck.Description, cx+18, cy+44, 12, t.secondary, 400, cardW-36)

		var kinds []string
		for _, entry := range deck.Widgets {
			kinds = append(kinds, widgetKindLabel(entry.Kind))
		}
		label60("包含："+strings.Join(kinds, " · "), cx+18, cy+84, 11.5, t.muted, 400, cardW-36)

		btnW := (cardW - 46) / 2
		Button60(t, "deck-replace-"+deck.ID, cx+18, cy+118, btnW, 32, "替换当前桌面", "", ButtonKindPrimary, a.Connected, func() {
			if a.widgetCount() > 0 {
				copyDeck := deck
				st.pendingReplaceDeck = &copyDeck
				a.requestRebuild()
				return
			}
			a.applyWidgetDeck(deck, true)
		})
		Button60(t, "deck-append-"+deck.ID, cx+28+btnW, cy+118, btnW, 32, "追加到桌面", "", ButtonKindSecondary, a.Connected, func() {
			st.pendingReplaceDeck = nil
			a.applyWidgetDeck(deck, false)
		})
	}
	rows := (len(presets) + cols - 1) / cols
	return curY + float32(rows)*(cardH+gap) + 16
}

func (a *App) applyWidgetDeck(deck widgetdeck.DeckFile, replace bool) {
	if !a.Connected {
		a.pushToast("请先连接点屿核心服务")
		return
	}
	st := a.widgetStudioState()
	existingIDs := map[string]bool{}
	var liveWidgets []any
	var liveGlass map[string]any
	if a.State != nil {
		liveWidgets, _ = a.State["desktopWidgets"].([]any)
		if settings, ok := a.State["settings"].(map[string]any); ok {
			liveGlass, _ = settings["DesktopWidgetGlass"].(map[string]any)
		}
	}
	if replace {
		st.replaceUndo = widgetdeck.CaptureReplaceUndoSnapshot(deck.Name, liveWidgets, liveGlass, len(deck.Widgets))
		for _, raw := range liveWidgets {
			if m, ok := raw.(map[string]any); ok {
				if id, _ := m["id"].(string); id != "" {
					a.command("widgetRemove", map[string]any{"id": id})
				}
			}
		}
	} else {
		for _, raw := range liveWidgets {
			if m, ok := raw.(map[string]any); ok {
				if id, _ := m["id"].(string); id != "" {
					existingIDs[id] = true
				}
			}
		}
	}
	payloads := deck.ToWidgetAddPayloads(existingIDs)
	for _, payload := range payloads {
		payload["style"] = "original"
		a.command("widgetAdd", payload)
	}
	if len(deck.Glass) > 0 {
		a.updateWidgetGlass(deck.Glass)
	}
	st.deckIsErr = false
	if replace {
		st.deckStatus = fmt.Sprintf("已替换应用桌搭「%s」（%d 款组件，可随时撤销还原）", deck.Name, len(payloads))
	} else {
		st.deckStatus = fmt.Sprintf("已追加桌搭「%s」（%d 款组件）", deck.Name, len(payloads))
	}
	a.pushToast(st.deckStatus)
	a.requestRebuild()
}

func (a *App) undoLastDeckReplace() {
	if !a.Connected {
		a.pushToast("请先连接点屿核心服务")
		return
	}
	st := a.widgetStudioState()
	if !st.replaceUndo.Active {
		return
	}
	snap := st.replaceUndo
	if a.State != nil {
		if list, ok := a.State["desktopWidgets"].([]any); ok {
			for _, raw := range list {
				if m, ok := raw.(map[string]any); ok {
					if id, _ := m["id"].(string); id != "" {
						a.command("widgetRemove", map[string]any{"id": id})
					}
				}
			}
		}
	}
	restored := snap.BuildRestorePayloads()
	for _, payload := range restored {
		a.command("widgetAdd", payload)
	}
	if len(snap.Glass) > 0 {
		a.updateWidgetGlass(snap.Glass)
	}
	st.replaceUndo = widgetdeck.ReplaceUndoSnapshot{}
	st.deckIsErr = false
	st.deckStatus = fmt.Sprintf("已撤销「%s」替换，恢复原桌面 %d 款组件", snap.DeckName, len(restored))
	a.pushToast(st.deckStatus)
	a.requestRebuild()
}

func (a *App) exportCurrentDeck() {
	st := a.widgetStudioState()
	var live []any
	if a.State != nil {
		live, _ = a.State["desktopWidgets"].([]any)
	}
	var glass map[string]any
	if a.State != nil {
		if settings, ok := a.State["settings"].(map[string]any); ok {
			glass, _ = settings["DesktopWidgetGlass"].(map[string]any)
		}
	}
	data, _, err := widgetdeck.ExportDeck(
		"我的点屿桌搭 "+time.Now().Format("01-02"),
		"由点屿控制中心导出的桌面小组件布局方案",
		"DotIsle 用户",
		live,
		glass,
	)
	if err != nil {
		st.deckIsErr = true
		st.deckStatus = "导出失败：" + err.Error()
		a.pushToast(st.deckStatus)
		a.requestRebuild()
		return
	}
	outDir := filepath.Join(a.exportBaseDir(), "WidgetExports")
	if err := os.MkdirAll(outDir, 0o755); err != nil {
		st.deckIsErr = true
		st.deckStatus = "创建导出目录失败：" + err.Error()
		a.requestRebuild()
		return
	}
	outPath := filepath.Join(outDir, "dotisle-deck-"+time.Now().Format("20060102-150405")+".dotisle-deck")
	if err := os.WriteFile(outPath, data, 0o644); err != nil {
		st.deckIsErr = true
		st.deckStatus = "写入桌搭文件失败：" + err.Error()
		a.requestRebuild()
		return
	}
	st.deckIsErr = false
	st.deckStatus = "已导出桌搭至：" + outPath
	a.pushToast("已导出 .dotisle-deck 桌搭方案")
	a.requestRebuild()
}

func (a *App) importDeckFromFile() {
	var owner uintptr
	if a.Win != nil {
		owner = a.Win.NativeHandle()
	}
	a.startAsync(func() {
		p := openFileDialog(owner, "导入点屿桌搭方案 (.dotisle-deck)", "点屿桌搭方案 (*.dotisle-deck;*.json)\x00*.dotisle-deck;*.json\x00所有文件\x00*.*\x00\x00", "")
		if strings.TrimSpace(p) == "" {
			return
		}
		raw, err := os.ReadFile(p)
		if err != nil {
			a.applyAsync(func() {
				st := a.widgetStudioState()
				st.deckIsErr = true
				st.deckStatus = "读取桌搭文件失败：" + err.Error()
				a.requestRebuild()
			})
			return
		}
		deck, err := widgetdeck.ParseAndValidateDeck(raw)
		a.applyAsync(func() {
			if err != nil {
				st := a.widgetStudioState()
				st.deckIsErr = true
				st.deckStatus = "桌搭校验未通过：" + err.Error()
				a.pushToast("桌搭文件校验失败")
				a.requestRebuild()
				return
			}
			a.applyWidgetDeck(deck, false)
		})
	}, nil)
}

// widgetStudioPage 渲染「点屿组件工坊 (AI)」全栈工作台。
func (a *App) widgetStudioPage(t *tokens60, x, y, w float32) float32 {
	st := a.widgetStudioState()
	lx := x + 20
	lw := w - 40
	curY := y + 14

	// 1) BYOK 模型配置卡
	card60(t, lx, curY, lw, 146, 0)
	heading60("点屿组件工坊 · BYOK 模型配置", lx+18, curY+14, 15, t.text, 280)

	// 模型接口协议切换（OpenAI 兼容 / Anthropic）与快捷预设
	px := lx + 280
	isOAI := st.provider.Provider != widgetstudio.ProviderAnthropic
	Button60(t, "studio-prov-oai", px, curY+11, 108, 26, "OpenAI 兼容", "", boolBtnKind(isOAI), !st.busy, func() {
		st.provider.Provider = widgetstudio.ProviderOpenAICompatible
		if strings.Contains(st.provider.BaseURL, "anthropic") {
			st.provider.BaseURL = "https://api.openai.com/v1"
			st.provider.Model = "gpt-4o-mini"
		}
		a.requestRebuild()
	})
	Button60(t, "studio-prov-ant", px+114, curY+11, 92, 26, "Anthropic", "", boolBtnKind(!isOAI), !st.busy, func() {
		st.provider.Provider = widgetstudio.ProviderAnthropic
		st.provider.BaseURL = "https://api.anthropic.com"
		if st.provider.Model == "" || strings.HasPrefix(st.provider.Model, "gpt-") || strings.HasPrefix(st.provider.Model, "deepseek") {
			st.provider.Model = "claude-3-5-sonnet-latest"
		}
		a.requestRebuild()
	})
	Button60(t, "studio-preset-ds", px+216, curY+11, 84, 26, "DeepSeek", "", ButtonKindInset, !st.busy, func() {
		st.provider.Provider = widgetstudio.ProviderOpenAICompatible
		st.provider.BaseURL = "https://api.deepseek.com/v1"
		st.provider.Model = "deepseek-chat"
		a.requestRebuild()
	})
	Button60(t, "studio-preset-ollama", px+306, curY+11, 96, 26, "本地 Ollama", "", ButtonKindInset, !st.busy, func() {
		st.provider.Provider = widgetstudio.ProviderOpenAICompatible
		st.provider.BaseURL = "http://127.0.0.1:11434/v1"
		st.provider.Model = "qwen2.5-coder:7b"
		a.requestRebuild()
	})
	Button60(t, "studio-save-cfg", lx+lw-108, curY+11, 90, 26, "保存配置", "", ButtonKindSecondary, !st.busy, func() {
		ws := widgetstudio.NewStudioWorkspace(a.Data)
		if err := ws.SaveProvider(st.provider); err != nil {
			st.statusIsErr = true
			st.statusText = "保存模型配置失败：" + err.Error()
		} else {
			st.statusIsErr = false
			st.statusText = "已本地保存 BYOK 模型配置（仅存储于本机，绝不随组件包外泄）"
			a.pushToast("已保存模型配置")
		}
		a.requestRebuild()
	})

	// 三列输入框：API 地址 / 模型名称 / API Key
	fieldW := (lw - 60) / 3
	a.studioTextField(t, lx+18, curY+52, fieldW, "API 地址", "https://api.openai.com/v1", &st.provider.BaseURL)
	a.studioTextField(t, lx+30+fieldW, curY+52, fieldW, "模型名称", "gpt-4o-mini / deepseek-chat", &st.provider.Model)
	a.studioTextField(t, lx+42+fieldW*2, curY+52, fieldW, "API Key（本地 Ollama 可留空）", "sk-...", &st.provider.APIKey)
	label60("安全声明：AI 仅输出受控的 DotIsle Schema v1 原生声明式 JSON，严禁任意脚本执行或未授权联网。", lx+18, curY+118, 11.5, t.muted, 400, lw-36)
	curY += 160

	// 2) 一句话创作与操作条
	card60(t, lx, curY, lw, 134, 0)
	heading60("一句话描述你想做的桌面小组件", lx+18, curY+14, 14.5, t.text, lw-220)

	// 目标尺寸快捷切换
	sizeChoices := []struct{ key, label string }{
		{"small", "2×2"},
		{"medium", "4×2"},
		{"large", "4×4"},
	}
	sx := lx + lw - 210
	for _, sc := range sizeChoices {
		sc := sc
		Button60(t, "studio-sz-"+sc.key, sx, curY+11, 58, 24, sc.label, "", boolBtnKind(st.targetSize == sc.key), true, func() {
			st.targetSize = sc.key
			a.requestRebuild()
		})
		sx += 64
	}

	a.studioTextField(t, lx+18, curY+44, lw-36, "", "例如：做一个极简每日喝水打卡卡，目标 8 杯，带环形进度条和 +1 杯按钮…", &st.prompt)

	// 动作按钮组
	btnY := curY + 90
	genLabel := "一句话生成"
	if st.busy {
		genLabel = "正在生成中…"
	}
	summary, issues := widgetstudio.ValidateSpec(st.specJSON)
	specValid := len(issues) == 0 && summary != nil

	Button60(t, "studio-generate", lx+18, btnY, 116, 30, genLabel, "", ButtonKindPrimary, !st.busy, func() {
		a.runStudioGenerate(false)
	})
	Button60(t, "studio-repair", lx+142, btnY, 112, 30, "AI 自动修复", "", ButtonKindSecondary, !st.busy && strings.TrimSpace(st.specJSON) != "", func() {
		a.runStudioGenerate(true)
	})
	Button60(t, "studio-save-draft", lx+262, btnY, 96, 30, "存为草稿", "", ButtonKindSecondary, !st.busy && strings.TrimSpace(st.specJSON) != "", func() {
		a.saveCurrentStudioDraft()
	})
	Button60(t, "studio-import-pkg", lx+366, btnY, 112, 30, "导入组件包", "", ButtonKindSecondary, !st.busy, func() {
		a.importStudioWidgetPackage()
	})
	Button60(t, "studio-export-pkg", lx+lw-262, btnY, 116, 30, "导出组件包", "", ButtonKindSecondary, specValid, func() {
		a.exportStudioWidgetPackage()
	})
	Button60(t, "studio-install", lx+lw-138, btnY, 120, 30, "安装到桌面", "", ButtonKindPrimary, a.Connected && specValid, func() {
		a.installStudioWidget()
	})
	curY += 148

	if st.statusText != "" {
		col := t.blue
		if st.statusIsErr {
			col = t.red
		}
		label60(st.statusText, lx+4, curY, 12, col, 500, lw-8)
		curY += 24
	}

	// 3) 下方双栏工作台：左侧模板与草稿列表 + 右侧实时审计与 JSON 源码编辑器
	leftW := float32(276)
	if lw < 780 {
		leftW = lw * 0.36
	}
	rightX := lx + leftW + 14
	rightW := lw - leftW - 14

	// 左栏：精选模板 + 我的草稿
	leftY := curY
	tpls := widgetstudio.BuiltinTemplates()
	tplCardH := float32(44 + len(tpls)*64)
	card60(t, lx, leftY, leftW, tplCardH, 0)
	heading60("官方精选模板", lx+14, leftY+12, 13.5, t.text, leftW-28)
	ty := leftY + 40
	for _, tpl := range tpls {
		tpl := tpl
		ui.Box().Style(style.Position(style.Absolute), style.Left(lx+12), style.Top(ty), style.Width(leftW-24), style.Height(56), style.Radius(8), style.Background(Col(t.inset))).IgnoreInput(true)
		heading60(tpl.Name, lx+22, ty+8, 12.5, t.text, leftW-98)
		label60(tpl.Description, lx+22, ty+28, 11, t.muted, 400, leftW-98)
		Button60(t, "studio-tpl-"+tpl.ID, lx+leftW-70, ty+14, 52, 26, "载入", "", ButtonKindSecondary, !st.busy, func() {
			st.activeDraftID = ""
			st.prompt = tpl.PromptHint
			st.specJSON = tpl.SpecJSON
			st.targetSize = tpl.DefaultSize
			st.statusIsErr = false
			st.statusText = "已载入模板「" + tpl.Name + "」，可直接安装或修改提示词二创"
			a.requestRebuild()
		})
		ty += 62
	}
	leftY += tplCardH + 12

	draftH := float32(52 + max(1, len(st.drafts))*58)
	card60(t, lx, leftY, leftW, draftH, 0)
	heading60(fmt.Sprintf("我的草稿 (%d)", len(st.drafts)), lx+14, leftY+12, 13.5, t.text, leftW-28)
	dy := leftY + 40
	if len(st.drafts) == 0 {
		label60("暂无本地草稿，生成后可点击「存为草稿」", lx+14, dy+8, 11.5, t.muted, 400, leftW-28)
	} else {
		for _, dr := range st.drafts {
			dr := dr
			ui.Box().Style(style.Position(style.Absolute), style.Left(lx+12), style.Top(dy), style.Width(leftW-24), style.Height(50), style.Radius(8), style.Background(Col(t.inset))).IgnoreInput(true)
			heading60(dr.Name, lx+20, dy+7, 12.5, t.text, leftW-132)
			label60(dr.Size+" · "+dr.ID, lx+20, dy+27, 11, t.muted, 400, leftW-132)
			Button60(t, "studio-dr-load-"+dr.ID, lx+leftW-108, dy+12, 46, 26, "打开", "", ButtonKindSecondary, !st.busy, func() {
				st.activeDraftID = dr.ID
				st.prompt = dr.Prompt
				st.specJSON = dr.SpecJSON
				st.targetSize = dr.Size
				a.requestRebuild()
			})
			Button60(t, "studio-dr-del-"+dr.ID, lx+leftW-58, dy+12, 40, 26, "删", "", ButtonKindInset, !st.busy, func() {
				ws := widgetstudio.NewStudioWorkspace(a.Data)
				next, _ := ws.DeleteDraft(dr.ID)
				st.drafts = next
				if st.activeDraftID == dr.ID {
					st.activeDraftID = ""
				}
				a.requestRebuild()
			})
			dy += 56
		}
	}
	leftEnd := leftY + draftH

	// 右栏：Schema v1 + 能力沙箱实时审计卡片 + 声明式 JSON 编辑框
	auditH := float32(108)
	if len(issues) > 0 {
		auditH = float32(76 + min(len(issues), 4)*20)
	}
	card60(t, rightX, curY, rightW, auditH, 0)
	if specValid {
		heading60("能力沙箱与规范校验：已通过", rightX+16, curY+14, 14, t.green, rightW-150)
		chip60(t, fmt.Sprintf("%d 节点 · %d 动作", summary.NodeCount, summary.ActionCount), rightX+rightW-136, curY+12, 120, 22, t.green, true)
		label60("组件："+summary.Name+" ("+summary.ID+")", rightX+16, curY+42, 12, t.text, 500, rightW-32)
		label60("沙箱权限："+summary.Audit.SummaryZh, rightX+16, curY+66, 12, t.secondary, 400, rightW-32)
	} else {
		heading60(fmt.Sprintf("校验发现 %d 项待修复问题", len(issues)), rightX+16, curY+14, 14, t.red, rightW-32)
		iy := curY + 42
		for idx := 0; idx < len(issues) && idx < 4; idx++ {
			iss := issues[idx]
			label60(fmt.Sprintf("• [%s] %s：%s", iss.Code, iss.Path, iss.MessageZh), rightX+16, iy, 11.5, t.red, 400, rightW-32)
			iy += 20
		}
	}

	jsonY := curY + auditH + 12
	const jsonCardH float32 = 340
	card60(t, rightX, jsonY, rightW, jsonCardH, 0)
	heading60("声明式组件规范 JSON（DotIsle Schema v1，支持直接编辑）", rightX+16, jsonY+12, 13, t.text, rightW-32)
	ui.Box().Style(style.Position(style.Absolute), style.Left(rightX+14), style.Top(jsonY+38), style.Width(rightW-28), style.Height(jsonCardH-52), style.Radius(8), style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)), style.Background(Col(t.inset))).IgnoreInput(true)
	specSig := ui.NewSignal(st.specJSON)
	ui.Effect(func() {
		if v := specSig.Get(); v != st.specJSON {
			st.specJSON = v
			a.Refresh()
		}
	})
	ui.TextInputBase(specSig).
		Placeholder("在此粘贴或编辑 DotIsle Schema v1 JSON…").
		Style(style.Position(style.Absolute), style.Left(rightX+22), style.Top(jsonY+46), style.Width(rightW-44), style.Height(jsonCardH-68), style.Font(UIFont), style.FontSize(11.5), style.TextColor(Col(t.text)), style.Background(style.Transparent), style.BorderWidth(0), style.BorderColor(style.Transparent)).
		Label("声明式组件规范 JSON").FocusRing(false)

	rightEnd := jsonY + jsonCardH
	return max(leftEnd, rightEnd) + 20
}

func (a *App) studioTextField(t *tokens60, x, y, w float32, title, placeholder string, target *string) {
	top := y
	if title != "" {
		label60(title, x, y, 11.5, t.secondary, 500, w)
		top += 18
	}
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(top), style.Width(w), style.Height(32), style.Radius(themes.RadiusControl60), style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)), style.Background(Col(t.inset))).IgnoreInput(true)
	sig := ui.NewSignal(*target)
	ui.Effect(func() {
		if v := sig.Get(); v != *target {
			*target = v
		}
	})
	ui.TextInputBase(sig).
		Placeholder(placeholder).
		Style(style.Position(style.Absolute), style.Left(x+10), style.Top(top+7), style.Width(w-20), style.Height(18), style.FixedLineHeight(18), style.Font(UIFont), style.FontSize(12), style.TextColor(Col(t.text)), style.Background(style.Transparent), style.BorderWidth(0), style.BorderColor(style.Transparent)).
		Label(firstStudioLabel(title, placeholder)).FocusRing(false)
}

func firstStudioLabel(a, b string) string {
	if strings.TrimSpace(a) != "" {
		return a
	}
	return b
}

func boolBtnKind(selected bool) int {
	if selected {
		return ButtonKindChipOn
	}
	return ButtonKindInset
}

func (a *App) runStudioGenerate(repairOnly bool) {
	st := a.widgetStudioState()
	if st.busy {
		return
	}
	cfg := st.provider.Normalize()
	if err := cfg.ValidateEndpoint(); err != nil {
		st.statusIsErr = true
		st.statusText = err.Error()
		a.requestRebuild()
		return
	}
	prompt := st.prompt
	spec := st.specJSON
	_, currentIssues := widgetstudio.ValidateSpec(spec)
	st.busy = true
	st.statusIsErr = false
	if repairOnly {
		st.statusText = "正在调用大模型自动修复声明式组件规范…"
	} else {
		st.statusText = "正在调用大模型生成 DotIsle Schema v1 原生小组件…"
	}
	a.requestRebuild()

	a.startAsync(func() {
		ctx, cancel := context.WithTimeout(context.Background(), time.Duration(cfg.TimeoutSec)*time.Second)
		defer cancel()
		var res widgetstudio.GenerateResult
		var err error
		if repairOnly {
			res, err = widgetstudio.RepairWidget(ctx, nil, cfg, spec, currentIssues)
		} else {
			res, err = widgetstudio.GenerateWidget(ctx, nil, cfg, prompt, spec)
		}
		a.applyAsync(func() {
			st := a.widgetStudioState()
			st.busy = false
			if err != nil {
				st.statusIsErr = true
				st.statusText = "生成失败：" + err.Error()
				a.requestRebuild()
				return
			}
			if strings.TrimSpace(res.SpecJSON) != "" {
				st.specJSON = res.SpecJSON
			}
			if len(res.Issues) == 0 {
				st.statusIsErr = false
				if res.Repaired {
					st.statusText = fmt.Sprintf("已通过 AI 自动修复并完成安全沙箱校验（共 %d 轮）", res.Attempts)
				} else {
					st.statusText = "生成完成并通过全部 Schema v1 与安全沙箱校验，可直接安装到桌面！"
				}
				a.pushToast("原生小组件已生成就绪")
			} else {
				st.statusIsErr = true
				st.statusText = fmt.Sprintf("已输出草稿，但仍有 %d 项校验问题，可点击「AI 自动修复」继续收敛", len(res.Issues))
			}
			a.requestRebuild()
		})
	}, nil)
}

func (a *App) saveCurrentStudioDraft() {
	st := a.widgetStudioState()
	summary, _ := widgetstudio.ValidateSpec(st.specJSON)
	name := "自定义组件"
	id := st.activeDraftID
	desc := ""
	if summary != nil {
		if summary.Name != "" {
			name = summary.Name
		}
		if id == "" && summary.ID != "" {
			id = summary.ID
		}
		desc = summary.Description
	}
	ws := widgetstudio.NewStudioWorkspace(a.Data)
	drafts, err := ws.SaveDraft(widgetstudio.DraftRecord{
		ID:          id,
		Name:        name,
		Description: desc,
		Prompt:      st.prompt,
		Size:        st.targetSize,
		SpecJSON:    st.specJSON,
	})
	if err != nil {
		st.statusIsErr = true
		st.statusText = "保存草稿失败：" + err.Error()
	} else {
		st.drafts = drafts
		st.activeDraftID = id
		st.statusIsErr = false
		st.statusText = "已保存草稿「" + name + "」到本地工坊工作区"
		a.pushToast("草稿已保存")
	}
	a.requestRebuild()
}

func (a *App) installStudioWidget() {
	st := a.widgetStudioState()
	payload, summary, err := widgetstudio.BuildWidgetAddPayload(
		st.specJSON, st.targetSize, a.widgetLibraryMaterial(), a.widgetLibraryOpacity(),
	)
	if err != nil {
		st.statusIsErr = true
		st.statusText = "无法安装：" + err.Error()
		a.requestRebuild()
		return
	}
	a.command("widgetAdd", payload)
	st.statusIsErr = false
	st.statusText = "已将「" + summary.Name + "」安装至桌面（使用当前选定的原生材质与光学参数）"
	a.pushToast("已安装「" + summary.Name + "」到桌面")
	a.requestRebuild()
}

func (a *App) exportStudioWidgetPackage() {
	st := a.widgetStudioState()
	data, pkg, err := widgetstudio.ExportDotIsleWidget(st.specJSON)
	if err != nil {
		st.statusIsErr = true
		st.statusText = "导出组件包失败：" + err.Error()
		a.requestRebuild()
		return
	}
	outDir := filepath.Join(a.exportBaseDir(), "WidgetExports")
	if err := os.MkdirAll(outDir, 0o755); err != nil {
		st.statusIsErr = true
		st.statusText = "创建导出目录失败：" + err.Error()
		a.requestRebuild()
		return
	}
	rawID, _ := pkg.Spec["id"].(string)
	safeName := strings.TrimSpace(rawID)
	if safeName == "" {
		safeName = "widget"
	}
	outPath := filepath.Join(outDir, safeName+".dotisle-widget")
	if err := os.WriteFile(outPath, data, 0o644); err != nil {
		st.statusIsErr = true
		st.statusText = "写入组件包失败：" + err.Error()
		a.requestRebuild()
		return
	}
	st.lastExport = outPath
	st.statusIsErr = false
	st.statusText = "已导出带 SHA-256 校验的组件包至：" + outPath
	a.pushToast("已导出 .dotisle-widget 组件包")
	a.requestRebuild()
}

func (a *App) importStudioWidgetPackage() {
	var owner uintptr
	if a.Win != nil {
		owner = a.Win.NativeHandle()
	}
	a.startAsync(func() {
		p := openFileDialog(owner, "导入点屿声明式组件包 (.dotisle-widget)", "点屿组件包 (*.dotisle-widget;*.json)\x00*.dotisle-widget;*.json\x00所有文件\x00*.*\x00\x00", "")
		if strings.TrimSpace(p) == "" {
			return
		}
		raw, err := os.ReadFile(p)
		if err != nil {
			a.applyAsync(func() {
				st := a.widgetStudioState()
				st.statusIsErr = true
				st.statusText = "读取组件包失败：" + err.Error()
				a.requestRebuild()
			})
			return
		}
		specJSON, audit, err := widgetstudio.ImportDotIsleWidget(raw)
		a.applyAsync(func() {
			st := a.widgetStudioState()
			if err != nil {
				st.statusIsErr = true
				st.statusText = "导入校验未通过：" + err.Error()
				a.pushToast("组件包安全校验未通过")
				a.requestRebuild()
				return
			}
			st.activeDraftID = ""
			st.specJSON = specJSON
			st.statusIsErr = false
			st.statusText = "已导入组件「" + audit.WidgetName + "」 · 沙箱审查：" + audit.SummaryZh
			a.pushToast("已导入组件包「" + audit.WidgetName + "」")
			a.requestRebuild()
		})
	}, nil)
}

func (a *App) exportBaseDir() string {
	if strings.TrimSpace(a.Data) != "" {
		return a.Data
	}
	return "."
}
