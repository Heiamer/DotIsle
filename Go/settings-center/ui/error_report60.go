// DotIsle 6.0 深度错误与诊断报告抓取器：
// 自动采集环境、多屏 DPI、二进制完整性、当前界面与全子系统状态、用户操作/IPC 轨迹、
// Go/C++ 结构化错误、崩溃转储与日志报错摘录，并输出面向开发者与 AI 排障的脱敏 Markdown 与 ZIP 诊断包。
package ui

import (
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"time"

	"dotisle/settings/diagnostics"
)

// BuildAIErrorReport60 组装当前运行态的完整脱敏错误诊断报告（可安全在离线或崩溃熔断态调用）。
func (a *App) BuildAIErrorReport60() diagnostics.AIErrorReport {
	a.ensureDiagnostics()
	a.SyncPrefsDiagnostics()

	bundle := a.BuildDiagnosticBundle()
	title, _ := a.title60(a.Page)
	var packetAgeMs int64 = -1
	if !a.packetAt.IsZero() {
		packetAgeMs = max(int64(0), time.Since(a.packetAt).Milliseconds())
	}
	uptime := time.Duration(0)
	if !a.startedAt.IsZero() {
		uptime = max(time.Duration(0), time.Since(a.startedAt))
	}
	exeDir := ""
	if exe, err := os.Executable(); err == nil {
		exeDir = filepath.Dir(exe)
	}

	uiCtx := diagnostics.UIContextSnapshot{
		Page:            a.Page,
		PageName:        title,
		SettingsTab:     a.SettingsTab,
		IslandBaseTab:   a.islandBaseTab,
		IslandAdvSubTab: a.islandAdvSubTab,
		WindowWidth:     a.shellW60,
		Dark:            a.Palette.Dark,
		HighContrast:    a.Palette.HighContrast,
		ReducedMotion:   a.Palette.ReducedMotion,
		DynamicColor:    a.Palette.DynamicColor,
		ViewPanicCount:  view60PanicCount.Load(),
		LastToast:       a.toast,
		LastPacketAgeMs: packetAgeMs,
		Connected:       a.Connected,
		ConnErr:         a.ConnErr,
	}

	report := diagnostics.BuildAIReport(diagnostics.AIReportInput{
		Bundle:         bundle,
		UpdateChannel:  stateString(a.State, "stable", "updateChannel"),
		ExeDir:         exeDir,
		Uptime:         uptime,
		UI:             uiCtx,
		Displays:       a.collectDisplaysForReport60(),
		Subsystems:     a.collectSubsystemsForReport60(),
		Breadcrumbs:    a.Breadcrumbs.Snapshot(),
		LogFiles:       diagnosticLogFiles(a.Data),
		ConfigSnapshot: a.collectConfigHighlights60(),
	})
	return report
}

func (a *App) collectDisplaysForReport60() []map[string]any {
	raw, _ := a.State["displays"].([]any)
	if len(raw) == 0 {
		return nil
	}
	out := make([]map[string]any, 0, len(raw))
	for _, item := range raw {
		if m, ok := item.(map[string]any); ok {
			out = append(out, diagnostics.RedactMap(m))
		}
	}
	return out
}

func (a *App) collectSubsystemsForReport60() map[string]any {
	s := a.settings()
	pCfg := a.persistentConfigSnapshot()
	pWidgets, _ := pCfg["widgets"].([]any)
	pEnabledCount := 0
	for _, raw := range pWidgets {
		if m, ok := raw.(map[string]any); ok && m["enabled"] == true {
			pEnabledCount++
		}
	}

	islandSub := map[string]any{
		"dockMode":            a.islandString("dockMode", "Top"),
		"material":            materialSelectedValue60(s, "IslandMaterial", "LiquidGlass"),
		"autoCompactWidth":    a.leafBool("AutoCompactWidth", true),
		"hideInFullscreen":    a.leafBool("HideInFullscreen", true),
		"hiddenDisplay":       a.islandString("HiddenDisplay", "Strip"),
		"progressBarStyle":    a.islandString("ProgressBarStyle", "Default"),
		"progressBarThumb":    a.islandString("ProgressBarThumb", "Default"),
		"animation":           a.leafBool("Animation", true),
		"reduceMotionEnabled": a.leafBool("ReduceMotionEnabled", false),
		"workbenchOpen":       stateBool(a.State, "workbenchOpen"),
		"activeCard":          stateString(a.State, "", "activeCard"),
		"invalidSettings":     stateBool(a.State, "invalidSettings"),
	}

	persistentSub := map[string]any{
		"mode":             persistentStr(pCfg, "mode", "active_only"),
		"layoutStyle":      persistentStr(pCfg, "layout_style", "pill"),
		"expandTrigger":    persistentStr(pCfg, "expand_trigger", "hover"),
		"hoverExpandMs":    pCfg["hover_expand_ms"],
		"autoCollapseMs":   pCfg["auto_collapse_ms"],
		"autoAvoidTopEdge": pCfg["auto_avoid_top_edge"] == true,
		"enabledWidgets":   pEnabledCount,
	}

	mediaSub := map[string]any{
		"playing":   stateBool(a.State, "isPlaying"),
		"source":    stateString(a.State, "", "source"),
		"hasLyrics": stateString(a.State, "", "line") != "",
		"canSeek":   stateBool(a.State, "canSeek"),
	}
	if pos, ok := stateFloat(a.State, "position"); ok {
		mediaSub["positionSec"] = pos
	}
	if dur, ok := stateFloat(a.State, "duration"); ok {
		mediaSub["durationSec"] = dur
	}

	quotaState, quotaCfg := a.quotaState60()
	readings := quotaReadings60(quotaState)
	okReadings := 0
	var errorSources []any
	for _, r := range readings {
		st := strings.TrimSpace(stateString(r, "", "status"))
		prov := stateString(r, stateString(r, "unknown", "id"), "provider")
		if st == "" || strings.EqualFold(st, "ok") || strings.EqualFold(st, "ready") {
			okReadings++
		} else {
			errorSources = append(errorSources, map[string]any{
				"provider": prov,
				"status":   diagnostics.RedactText(st, 120),
			})
		}
	}
	historyList, _ := quotaState["history"].([]any)
	quotaSub := map[string]any{
		"enabled":      quotaCfg["enabled"] == true,
		"readingCount": len(readings),
		"okCount":      okReadings,
		"historyCount": len(historyList),
		"errorSources": errorSources,
	}

	shelfMap, _ := a.State["fileShelf"].(map[string]any)
	shelfItems, _ := shelfMap["items"].([]any)
	clipMap, _ := a.State["clipboardHistory"].(map[string]any)
	clipItems, _ := clipMap["items"].([]any)

	calState, calCfg := a.calendarState60()
	calSources := calendarList60(calState, "sources")
	calEvents := calendarList60(calState, "events")

	mailStatus := ""
	mailErr := ""
	if entry := a.mail.active(); entry != nil {
		mailStatus = entry.status
		if strings.Contains(mailStatus, "失败") || strings.Contains(mailStatus, "错误") || strings.Contains(mailStatus, "超时") {
			mailErr = diagnostics.RedactText(mailStatus, 140)
		}
	}

	mmCfg, _ := s["multiMonitor"].(map[string]any)
	mmSub := map[string]any{
		"enabled": mmCfg["enabled"] == true,
		"mode":    stateString(mmCfg, "primary", "mode"),
	}

	return map[string]any{
		"island":       islandSub,
		"persistent":   persistentSub,
		"media":        mediaSub,
		"aiQuota":      quotaSub,
		"fileShelf":    map[string]any{"enabled": shelfMap["enabled"] == true, "itemCount": len(shelfItems)},
		"clipboard":    map[string]any{"enabled": clipMap["enabled"] == true, "itemCount": len(clipItems)},
		"calendar":     map[string]any{"enabled": calCfg["enabled"] == true, "sourceCount": len(calSources), "eventCount": len(calEvents)},
		"mail":         map[string]any{"accountCount": len(a.mail.accounts), "status": diagnostics.RedactText(mailStatus, 120), "error": mailErr},
		"multiMonitor": mmSub,
	}
}

func (a *App) collectConfigHighlights60() map[string]any {
	s := a.settings()
	keys := []string{
		"dockMode", "IslandMaterial", "AutoCompactWidth", "HideInFullscreen", "HiddenDisplay",
		"ProgressBarStyle", "ProgressBarThumb", "LyricTransitionMode", "WordMotionMode",
		"Animation", "ReduceMotionEnabled", "IslandKeepVisibleEnabled",
		"AutoCheckUpdatesEnabled", "UpdateChannel", "UpdateMirror",
		"BrowserMediaEnabled", "PlayerFilterMode", "SystemStateHintsEnabled",
		"FileShelfEnabled", "ClipboardHistoryEnabled", "VerificationCodeEnabled",
	}
	out := make(map[string]any, len(keys))
	for _, k := range keys {
		if v, ok := s[k]; ok {
			out[k] = v
		}
	}
	if p, ok := s["persistent"].(map[string]any); ok {
		out["persistent"] = p
	}
	return diagnostics.RedactMap(out)
}

// cachedFeedbackReport60 返回缓存的错误报告，避免 view60 每帧做磁盘扫描或 IPC 调用。
func (a *App) cachedFeedbackReport60(forceRefresh bool) (diagnostics.AIErrorReport, string) {
	st := a.signals()
	if !forceRefresh && st.feedbackReportReady {
		return st.feedbackReport, st.feedbackReportMD
	}
	rep := a.BuildAIErrorReport60()
	md := diagnostics.FormatAIReportMarkdown(rep)
	st.feedbackReport = rep
	st.feedbackReportMD = md
	st.feedbackReportReady = true
	return rep, md
}

func (a *App) diagnosticsOutputDir60() string {
	if strings.TrimSpace(a.Data) != "" {
		return filepath.Join(a.Data, "Diagnostics")
	}
	return filepath.Join(os.TempDir(), "DotIsle-Diagnostics")
}

// ExportAIErrorReportFile60 生成最新 Markdown 错误报告文件并返回落盘路径。
func (a *App) ExportAIErrorReportFile60() (string, error) {
	rep, _ := a.cachedFeedbackReport60(true)
	return diagnostics.WriteErrorReportMarkdown(a.diagnosticsOutputDir60(), rep)
}

// ExportAIErrorBundleZIP60 生成包含 ERROR_REPORT_FOR_AI.md 与全量 JSON/日志的诊断 ZIP 包。
func (a *App) ExportAIErrorBundleZIP60() (string, error) {
	rep, _ := a.cachedFeedbackReport60(true)
	bundle := a.BuildDiagnosticBundle()
	bundle.AIReport = &rep
	return diagnostics.WriteBundleToFile(a.diagnosticsOutputDir60(), "zip", bundle)
}

// revealFileInExplorer60 在 Windows 资源管理器中高亮展示刚导出的错误报告文件（无窗口测试环境静默跳过）。
func revealFileInExplorer60(path string) {
	if runtime.GOOS != "windows" || strings.TrimSpace(path) == "" {
		return
	}
	_ = exec.Command("explorer.exe", "/select,"+filepath.Clean(path)).Start()
}
