package diagnostics

import (
	"bufio"
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"slices"
	"strings"
	"time"
)

const (
	SeverityCritical = "CRITICAL"
	SeverityWarn     = "WARN"
	SeverityInfo     = "INFO"
)

// DiagnosticFinding 表示抓取模块自动识别出的一条异常线索，包含严重级别、子系统、证据与推荐排查源码路径。
type DiagnosticFinding struct {
	Severity    string   `json:"severity"`
	Code        string   `json:"code"`
	Subsystem   string   `json:"subsystem"`
	Title       string   `json:"title"`
	Evidence    string   `json:"evidence"`
	SourceHints []string `json:"sourceHints,omitempty"`
}

// RuntimeInventory 检查可执行目录旁的 5 个核心二进制与 13 个 C++ 模块 DLL 完整性。
type RuntimeInventory struct {
	Checked       bool     `json:"checked"`
	ExpectedCount int      `json:"expectedCount"`
	PresentCount  int      `json:"presentCount"`
	Missing       []string `json:"missing,omitempty"`
	Unexpected    []string `json:"unexpected,omitempty"`
	HasInventory  bool     `json:"hasRuntimeFilesJson"`
}

// EnvironmentSnapshot 汇总脱敏后的系统、进程与二进制完整性快照。
type EnvironmentSnapshot struct {
	AppVersion       string           `json:"appVersion"`
	UpdateChannel    string           `json:"updateChannel,omitempty"`
	OSVersion        string           `json:"osVersion"`
	Arch             string           `json:"arch"`
	NumCPU           int              `json:"numCPU"`
	GoVersion        string           `json:"goVersion"`
	Goroutines       int              `json:"goroutines"`
	HeapAllocMB      float64          `json:"heapAllocMB"`
	HeapSysMB        float64          `json:"heapSysMB"`
	UptimeSec        int64            `json:"uptimeSec"`
	DataDir          string           `json:"dataDir,omitempty"`
	RuntimeInventory RuntimeInventory `json:"runtimeInventory"`
}

// UIContextSnapshot 记录生成报告瞬间控制中心的页面路由、窗口尺寸、外观主题与 UI 异常计数。
type UIContextSnapshot struct {
	Page            int     `json:"page"`
	PageName        string  `json:"pageName"`
	SettingsTab     uint8   `json:"settingsTab"`
	IslandBaseTab   int     `json:"islandBaseTab"`
	IslandAdvSubTab int     `json:"islandAdvSubTab"`
	WindowWidth     float32 `json:"windowWidth"`
	Dark            bool    `json:"dark"`
	HighContrast    bool    `json:"highContrast"`
	ReducedMotion   bool    `json:"reducedMotion"`
	DynamicColor    bool    `json:"dynamicColor"`
	ViewPanicCount  int64   `json:"viewPanicCount"`
	LastToast       string  `json:"lastToast,omitempty"`
	LastPacketAgeMs int64   `json:"lastPacketAgeMs"`
	Connected       bool    `json:"connected"`
	ConnErr         string  `json:"connErr,omitempty"`
}

// LogFileTail 按文件保留尾部日志并优先提取 ERROR/WARN/PANIC/FAIL/EXCEPTION 关键行（全部脱敏）。
type LogFileTail struct {
	File       string   `json:"file"`
	TotalLines int      `json:"totalLines"`
	ErrorLines []string `json:"errorLines,omitempty"`
	TailLines  []string `json:"tailLines,omitempty"`
}

// AIReportInput 为构建全量错误诊断报告的输入上下文。
type AIReportInput struct {
	Bundle         DiagnosticBundle
	UpdateChannel  string
	ExeDir         string
	Uptime         time.Duration
	UI             UIContextSnapshot
	Displays       []map[string]any
	Subsystems     map[string]any
	Breadcrumbs    []Breadcrumb
	LogFiles       []string
	ConfigSnapshot map[string]any
}

// AIErrorReport 是面向开发者与 AI 排障代理的一站式结构化脱敏错误报告。
type AIErrorReport struct {
	ReportID        string              `json:"reportId"`
	SchemaVersion   int                 `json:"schemaVersion"`
	Redacted        bool                `json:"redacted"`
	GeneratedAt     time.Time           `json:"generatedAt"`
	Verdict         string              `json:"verdict"`
	Findings        []DiagnosticFinding `json:"findings"`
	Environment     EnvironmentSnapshot `json:"environment"`
	UIContext       UIContextSnapshot   `json:"uiContext"`
	Displays        []map[string]any    `json:"displays,omitempty"`
	Subsystems      map[string]any      `json:"subsystems,omitempty"`
	ConnStatus      ConnStatusSnapshot  `json:"connStatus"`
	PrefsStatus     PrefsDiagStatus     `json:"prefsStatus"`
	NativeIPCStatus map[string]any      `json:"nativeIpcStatus,omitempty"`
	NativeLastError string              `json:"nativeLastError,omitempty"`
	NativeErrSum    map[string]any      `json:"nativeErrorSummary,omitempty"`
	Breadcrumbs     []Breadcrumb        `json:"breadcrumbs,omitempty"`
	GoErrors        []ErrorEvent        `json:"goErrors,omitempty"`
	NativeErrors    []map[string]any    `json:"nativeErrors,omitempty"`
	CrashDumps      []CrashDumpInfo     `json:"crashDumps,omitempty"`
	LogTails        []LogFileTail       `json:"logTails,omitempty"`
	ConfigHighlight map[string]any      `json:"configHighlights,omitempty"`
}

// expectedRuntimeFiles 对齐 DotIsle v6.0 交付红线：5 个核心正式二进制 + 13 个服务模块 DLL。
var expectedRuntimeFiles = []string{
	"LyricIsland.exe",
	"LyricIsland.Center.exe",
	"DotIsle.Updater.exe",
	"dotisle_core.dll",
	"dotisle_desktop.dll",
	"dotisle_automation.dll",
	"dotisle_devices.dll",
	"dotisle_focus.dll",
	"dotisle_glow.dll",
	"dotisle_history.dll",
	"dotisle_lyrics.dll",
	"dotisle_music.dll",
	"dotisle_notifications.dll",
	"dotisle_osd.dll",
	"dotisle_sound.dll",
	"dotisle_themes.dll",
	"dotisle_todos.dll",
	"dotisle_widgets.dll",
}

// InspectRuntimeBinaries 检查运行目录中的核心二进制与模块 DLL 是否缺失，以及是否混入调试/夹具产物。
func InspectRuntimeBinaries(exeDir string) RuntimeInventory {
	inv := RuntimeInventory{
		ExpectedCount: len(expectedRuntimeFiles),
	}
	exeDir = strings.TrimSpace(exeDir)
	if exeDir == "" {
		return inv
	}
	// 仅在目录包含 LyricIsland.exe 或 LyricIsland.Center.exe 时判定为正式运行目录，避免 go test 临时目录误报。
	_, hasIsland := os.Stat(filepath.Join(exeDir, "LyricIsland.exe"))
	_, hasCenter := os.Stat(filepath.Join(exeDir, "LyricIsland.Center.exe"))
	if hasIsland != nil && hasCenter != nil {
		return inv
	}
	inv.Checked = true
	for _, name := range expectedRuntimeFiles {
		if info, err := os.Stat(filepath.Join(exeDir, name)); err == nil && !info.IsDir() {
			inv.PresentCount++
		} else {
			inv.Missing = append(inv.Missing, name)
		}
	}
	if info, err := os.Stat(filepath.Join(exeDir, "Assets", "RuntimeFiles.json")); err == nil && !info.IsDir() {
		inv.HasInventory = true
	}
	if entries, err := os.ReadDir(exeDir); err == nil {
		for _, entry := range entries {
			if entry.IsDir() {
				continue
			}
			lower := strings.ToLower(entry.Name())
			if strings.HasSuffix(lower, ".pdb") || lower == "focus-broken.dll" || lower == "focus-probe.dll" {
				inv.Unexpected = append(inv.Unexpected, entry.Name())
			}
		}
	}
	return inv
}

// CollectStructuredLogTails 按文件扫描日志，保留最近 tailLimit 行并额外提取最多 errLimit 条异常/崩溃/报错行。
func CollectStructuredLogTails(paths []string, errLimit, tailLimit int) []LogFileTail {
	if errLimit <= 0 {
		errLimit = 25
	}
	if tailLimit <= 0 {
		tailLimit = 25
	}
	out := make([]LogFileTail, 0, len(paths))
	seen := map[string]bool{}
	for _, p := range paths {
		p = strings.TrimSpace(p)
		if p == "" || seen[p] {
			continue
		}
		seen[p] = true
		info, err := os.Lstat(p)
		if err != nil || info.IsDir() || info.Mode()&os.ModeSymlink != 0 {
			continue
		}
		f, err := os.Open(p)
		if err != nil {
			continue
		}
		var errLines []string
		var tail []string
		total := 0
		sc := bufio.NewScanner(f)
		sc.Buffer(make([]byte, 0, 16*1024), 256*1024)
		for sc.Scan() {
			raw := strings.TrimSpace(sc.Text())
			if raw == "" {
				continue
			}
			total++
			clean := RedactText(raw, 420)
			if isInterestingLogLine(clean) {
				entry := fmt.Sprintf("L%d: %s", total, clean)
				if len(errLines) >= errLimit {
					copy(errLines, errLines[1:])
					errLines[len(errLines)-1] = entry
				} else {
					errLines = append(errLines, entry)
				}
			}
			lineWithNo := fmt.Sprintf("L%d: %s", total, clean)
			if len(tail) >= tailLimit {
				copy(tail, tail[1:])
				tail[len(tail)-1] = lineWithNo
			} else {
				tail = append(tail, lineWithNo)
			}
		}
		_ = f.Close()
		if total > 0 {
			out = append(out, LogFileTail{
				File:       filepath.Base(p),
				TotalLines: total,
				ErrorLines: errLines,
				TailLines:  tail,
			})
		}
	}
	return out
}

func isInterestingLogLine(line string) bool {
	lower := strings.ToLower(line)
	for _, kw := range []string{
		"error", "err ", "[err]", "fatal", "panic", "crash", "exception",
		"fail", "warn", "timeout", "corrupt", "denied", "0xc000", "hresult",
		"失败", "异常", "崩溃", "超时", "无效", "损坏",
	} {
		if strings.Contains(lower, kw) {
			return true
		}
	}
	return false
}

func newReportID(now time.Time) string {
	var b [2]byte
	_, _ = rand.Read(b[:])
	return fmt.Sprintf("DI-%s-%s", now.UTC().Format("20060102-150405"), strings.ToUpper(hex.EncodeToString(b[:])))
}

// BuildAIReport 组装面向开发者与 AI 的全量结构化脱敏错误报告，并运行自动异常诊断引擎。
func BuildAIReport(in AIReportInput) AIErrorReport {
	bundle := in.Bundle
	now := bundle.GeneratedAt
	if now.IsZero() {
		now = time.Now().UTC()
	}
	var ms runtime.MemStats
	runtime.ReadMemStats(&ms)

	uiCtx := in.UI
	uiCtx.LastToast = RedactText(uiCtx.LastToast, 256)
	uiCtx.ConnErr = RedactText(uiCtx.ConnErr, 256)
	if uiCtx.PageName == "" {
		uiCtx.PageName = fmt.Sprintf("Page#%d", uiCtx.Page)
	}

	// 从 NativeDiagnostics 中提取高信噪比字段
	var nativeIPC map[string]any
	var nativeErrSum map[string]any
	var nativeErrors []map[string]any
	var nativeLastErr string
	displays := in.Displays
	if bundle.NativeDiagnostics != nil {
		if m, ok := bundle.NativeDiagnostics["ipcStatus"].(map[string]any); ok {
			nativeIPC = RedactMap(m)
		}
		if m, ok := bundle.NativeDiagnostics["errorSummary"].(map[string]any); ok {
			nativeErrSum = RedactMap(m)
		}
		if s, ok := bundle.NativeDiagnostics["lastError"].(string); ok && strings.TrimSpace(s) != "" {
			nativeLastErr = RedactText(s, 400)
		}
		if rawList, ok := bundle.NativeDiagnostics["recentErrors"].([]any); ok {
			for _, item := range rawList {
				if m, ok := item.(map[string]any); ok {
					nativeErrors = append(nativeErrors, RedactMap(m))
				}
			}
		}
		if len(displays) == 0 {
			if rawDisp, ok := bundle.NativeDiagnostics["displays"].([]any); ok {
				for _, item := range rawDisp {
					if m, ok := item.(map[string]any); ok {
						displays = append(displays, RedactMap(m))
					}
				}
			}
		}
	}
	if len(displays) > 0 {
		scrubbed := make([]map[string]any, 0, len(displays))
		for _, d := range displays {
			scrubbed = append(scrubbed, RedactMap(d))
		}
		displays = scrubbed
	}

	cfgHighlights := RedactMap(in.ConfigSnapshot)
	if cfgHighlights == nil && bundle.ConfigSnapshot != nil {
		cfgHighlights = RedactMap(bundle.ConfigSnapshot)
	}

	logTails := CollectStructuredLogTails(in.LogFiles, 25, 25)
	if len(logTails) == 0 && len(bundle.LogSummary) > 0 {
		tail := make([]string, 0, len(bundle.LogSummary))
		var errs []string
		for i, line := range bundle.LogSummary {
			clean := RedactText(line, 420)
			entry := fmt.Sprintf("L%d: %s", i+1, clean)
			tail = append(tail, entry)
			if isInterestingLogLine(clean) {
				errs = append(errs, entry)
			}
		}
		logTails = []LogFileTail{{
			File:       "logs-summary.txt",
			TotalLines: len(tail),
			ErrorLines: errs,
			TailLines:  tail,
		}}
	}

	crumbs := make([]Breadcrumb, len(in.Breadcrumbs))
	for i, c := range in.Breadcrumbs {
		c.Target = RedactText(c.Target, 128)
		c.Detail = RedactText(c.Detail, 256)
		crumbs[i] = c
	}

	env := EnvironmentSnapshot{
		AppVersion:       bundle.Metadata.AppVersion,
		UpdateChannel:    strings.TrimSpace(in.UpdateChannel),
		OSVersion:        OSVersionString(),
		Arch:             runtime.GOARCH,
		NumCPU:           runtime.NumCPU(),
		GoVersion:        runtime.Version(),
		Goroutines:       runtime.NumGoroutine(),
		HeapAllocMB:      float64(ms.Alloc) / (1024 * 1024),
		HeapSysMB:        float64(ms.Sys) / (1024 * 1024),
		UptimeSec:        int64(in.Uptime.Seconds()),
		DataDir:          bundle.Metadata.DataDir,
		RuntimeInventory: InspectRuntimeBinaries(in.ExeDir),
	}
	if env.AppVersion == "" {
		env.AppVersion = "6.0.3"
	}
	if env.UpdateChannel == "" {
		env.UpdateChannel = "stable"
	}

	report := AIErrorReport{
		ReportID:        newReportID(now),
		SchemaVersion:   1,
		Redacted:        true,
		GeneratedAt:     now.UTC(),
		Environment:     env,
		UIContext:       uiCtx,
		Displays:        displays,
		Subsystems:      RedactMap(in.Subsystems),
		ConnStatus:      bundle.ConnStatus,
		PrefsStatus:     bundle.PrefsStatus,
		NativeIPCStatus: nativeIPC,
		NativeLastError: nativeLastErr,
		NativeErrSum:    nativeErrSum,
		Breadcrumbs:     crumbs,
		GoErrors:        bundle.ErrorRing.Entries,
		NativeErrors:    nativeErrors,
		CrashDumps:      bundle.CrashDumps,
		LogTails:        logTails,
		ConfigHighlight: cfgHighlights,
	}

	report.Findings = DetectFindings(&report, bundle.NativeDiagnostics)
	report.Verdict = summarizeVerdict(report.Findings)
	return report
}

// DetectFindings 对抓取到的运行数据做自动化异常检测，输出带源码定位线索的结构化诊断列表。
func DetectFindings(r *AIErrorReport, nativeDiag map[string]any) []DiagnosticFinding {
	var findings []DiagnosticFinding
	add := func(sev, code, sub, title, evidence string, hints ...string) {
		findings = append(findings, DiagnosticFinding{
			Severity:    sev,
			Code:        code,
			Subsystem:   sub,
			Title:       title,
			Evidence:    RedactText(evidence, 360),
			SourceHints: hints,
		})
	}

	// 1. 崩溃熔断与 CrashDumps
	if nativeDiag != nil {
		if cr, ok := nativeDiag["crashRecovery"].(map[string]any); ok {
			if cr["circuitOpen"] == true {
				notice, _ := cr["recoveryNotice"].(string)
				add(SeverityCritical, "ISLAND_CRASH_CIRCUIT_OPEN", "island-core",
					"灵动岛内核触发崩溃熔断",
					fmt.Sprintf("circuitOpen=true; notice=%s", notice),
					"Cpp/island-core/src/launcher.cpp", "Go/settings-center/island/")
			}
		}
	}
	if len(r.CrashDumps) > 0 {
		newest := r.CrashDumps[0]
		add(SeverityCritical, "CRASH_DUMPS_FOUND", "island-core",
			fmt.Sprintf("检测到 %d 份内核崩溃转储 (.dmp)", len(r.CrashDumps)),
			fmt.Sprintf("最新转储: %s (%d bytes, %s)", newest.Name, newest.SizeBytes, newest.ModifiedAt.Format(time.RFC3339)),
			"Cpp/island-core/src/launcher.cpp", "Cpp/island-core/src/crash_dump_and_log_core.h")
	}

	// 2. UI 渲染 Panic 恢复
	if r.UIContext.ViewPanicCount > 0 {
		add(SeverityCritical, "UI_VIEW_PANIC_RECOVERED", "settings-center-ui",
			fmt.Sprintf("控制中心渲染期间捕获到 %d 次 panic", r.UIContext.ViewPanicCount),
			fmt.Sprintf("page=%s(%d) settingsTab=%d islandTab=%d/%d", r.UIContext.PageName, r.UIContext.Page, r.UIContext.SettingsTab, r.UIContext.IslandBaseTab, r.UIContext.IslandAdvSubTab),
			"Go/settings-center/ui/shell60.go", "Go/settings-center/ui/root.go")
	}

	// 3. 运行时二进制缺失或混入非正式文件
	if inv := r.Environment.RuntimeInventory; inv.Checked {
		if len(inv.Missing) > 0 {
			add(SeverityCritical, "RUNTIME_BINARIES_MISSING", "packaging",
				fmt.Sprintf("运行目录缺失 %d 个核心组件/DLL", len(inv.Missing)),
				"missing="+strings.Join(inv.Missing, ", "),
				"Cpp/island-core/CMakeLists.txt", "build/e2e_cpp_release.py")
		}
		if len(inv.Unexpected) > 0 {
			add(SeverityWarn, "RUNTIME_IMPURE_FILES", "packaging",
				"运行目录包含测试夹具或调试符号文件",
				"unexpected="+strings.Join(inv.Unexpected, ", "),
				"build/e2e_cpp_release.py")
		}
	}

	// 4. IPC 离线 / 断连 / 连续失败
	if !r.ConnStatus.Connected || !r.UIContext.Connected {
		detail := "控制中心与 LyricIsland.exe 命名管道未连接"
		if r.ConnStatus.CurrentError != nil {
			detail = fmt.Sprintf("code=%s reason=%s fails=%d cmd=%s",
				r.ConnStatus.CurrentError.Code, r.ConnStatus.CurrentError.Reason,
				r.ConnStatus.ConsecutiveFails, r.ConnStatus.CurrentError.Command)
		} else if r.UIContext.ConnErr != "" {
			detail = r.UIContext.ConnErr
		}
		add(SeverityCritical, "IPC_DISCONNECTED", "ipc",
			"内核 IPC 连接断开或未启动",
			detail,
			"Go/settings-center/island/", "Cpp/island-core/src/model.cpp")
	} else if r.ConnStatus.DisconnectCount > 0 && r.ConnStatus.LastError != nil {
		add(SeverityWarn, "IPC_RECONNECTED_AFTER_ERROR", "ipc",
			fmt.Sprintf("本次会话发生过 %d 次 IPC 断连重连", r.ConnStatus.DisconnectCount),
			fmt.Sprintf("lastCode=%s reason=%s", r.ConnStatus.LastError.Code, r.ConnStatus.LastError.Reason),
			"Go/settings-center/island/", "Cpp/island-core/src/model.cpp")
	}

	// 5. 本地偏好设置损坏或只读
	if r.PrefsStatus.Corrupt || r.PrefsStatus.ReadOnly {
		add(SeverityWarn, "PREFS_DEGRADED", "prefs",
			"本地偏好设置处于损坏或只读状态",
			fmt.Sprintf("corrupt=%v readOnly=%v err=%s", r.PrefsStatus.Corrupt, r.PrefsStatus.ReadOnly, r.PrefsStatus.LoadError),
			"Go/settings-center/prefs/")
	}

	// 6. C++ 内核 invalidSettings / lastError / recentErrors
	if nativeDiag != nil && nativeDiag["invalidSettings"] == true {
		add(SeverityWarn, "NATIVE_INVALID_SETTINGS", "config",
			"C++ 内核检测到配置文件包含无效项",
			fmt.Sprintf("lastError=%s", r.NativeLastError),
			"Cpp/island-core/src/model.cpp", "Cpp/island-core/src/config_backup.cpp")
	}
	if r.NativeLastError != "" {
		add(SeverityWarn, "NATIVE_LAST_ERROR", "island-core",
			"C++ 内核上报最近一次运行时错误",
			r.NativeLastError,
			"Cpp/island-core/src/model.cpp")
	}
	if len(r.NativeErrors) > 0 {
		last := r.NativeErrors[len(r.NativeErrors)-1]
		add(SeverityWarn, "NATIVE_RECENT_ERRORS", "island-core",
			fmt.Sprintf("C++ 内核记录到 %d 条近期错误事件", len(r.NativeErrors)),
			fmt.Sprintf("latest=%v", compactJSONOneLine(last, 240)),
			"Cpp/island-core/src/model.cpp")
	}

	// 7. Go ErrorRing 报错（含 IPC COMMAND_REJECTED 等）
	if len(r.GoErrors) > 0 {
		last := r.GoErrors[len(r.GoErrors)-1]
		sev := SeverityWarn
		if last.Code == "COMMAND_REJECTED" || last.Category == CategoryRuntime {
			sev = SeverityWarn
		}
		hints := hintsForCategory(last.Category, last.Context)
		add(sev, "GO_RUNTIME_ERRORS", string(last.Category),
			fmt.Sprintf("控制中心捕获到 %d 条运行错误（最新：%s）", len(r.GoErrors), last.Code),
			fmt.Sprintf("[%s] %s (ctx=%s, src=%s)", last.Code, last.Message, last.Context, last.Source),
			hints...)
	}

	// 8. 异常日志行（例如 async-panic.log / view-panic.txt / runtime.log 中的错误）
	for _, lt := range r.LogTails {
		if len(lt.ErrorLines) > 0 {
			sev := SeverityWarn
			if strings.Contains(strings.ToLower(lt.File), "panic") {
				sev = SeverityCritical
			}
			add(sev, "LOG_ERROR_LINES", "logs",
				fmt.Sprintf("日志 %s 含 %d 条异常/报错记录", lt.File, len(lt.ErrorLines)),
				lt.ErrorLines[len(lt.ErrorLines)-1],
				"Cpp/island-core/src/launcher.cpp", "Go/settings-center/ui/async_panic.go")
		}
	}

	// 9. AI 额度来源异常状态
	if r.Subsystems != nil {
		if quota, ok := r.Subsystems["aiQuota"].(map[string]any); ok {
			if errs, ok := quota["errorSources"].([]any); ok && len(errs) > 0 {
				add(SeverityWarn, "AI_QUOTA_SOURCE_ERRORS", "ai-quota",
					fmt.Sprintf("有 %d 个 AI 额度来源处于错误/未授权状态", len(errs)),
					compactJSONOneLine(errs, 260),
					"Cpp/island-core/src/ai_quota.cpp", "Go/settings-center/ui/quota_sources60.go")
			}
		}
		if mail, ok := r.Subsystems["mail"].(map[string]any); ok {
			if st, _ := mail["error"].(string); st != "" {
				add(SeverityWarn, "MAIL_SYNC_ERROR", "mailbox",
					"智能邮箱同步存在异常状态",
					st,
					"Go/settings-center/mailbox/", "Go/settings-center/ui/mail_page60.go")
			}
		}
	}

	// 10. 多屏 / 混合 DPI 提示（给 AI 排查视觉错位/裁切/热区偏移提供关键环境线索）
	if len(r.Displays) > 1 {
		scales := map[string]bool{}
		for _, d := range r.Displays {
			if sc, ok := d["scale"]; ok {
				scales[fmt.Sprintf("%v", sc)] = true
			} else if dpi, ok := d["dpi"]; ok {
				scales[fmt.Sprintf("%v", dpi)] = true
			}
		}
		if len(scales) > 1 {
			add(SeverityInfo, "MULTI_MONITOR_MIXED_DPI", "display",
				fmt.Sprintf("检测到 %d 块显示器且存在混合 DPI 缩放", len(r.Displays)),
				"如反馈定位/缩放/裁切问题，请重点检查跨屏坐标与 DPI 换算",
				"Cpp/island-core/src/host.cpp", "Cpp/island-core/src/renderer.cpp")
		}
	}

	// 按严重程度排序：CRITICAL > WARN > INFO
	severityRank := func(s string) int {
		switch s {
		case SeverityCritical:
			return 0
		case SeverityWarn:
			return 1
		default:
			return 2
		}
	}
	slices.SortStableFunc(findings, func(a, b DiagnosticFinding) int {
		return severityRank(a.Severity) - severityRank(b.Severity)
	})
	return findings
}

func hintsForCategory(cat ErrorCategory, ctx string) []string {
	lowerCtx := strings.ToLower(ctx)
	switch {
	case strings.Contains(lowerCtx, "progressbar") || strings.Contains(lowerCtx, "lyric") || strings.Contains(lowerCtx, "music"):
		return []string{"Go/settings-center/ui/music_stage60.go", "Cpp/island-core/src/model.cpp", "Cpp/island-core/src/skia_island_cards.cpp"}
	case strings.Contains(lowerCtx, "persistent") || strings.Contains(lowerCtx, "workbench"):
		return []string{"Go/settings-center/ui/persistent_card60.go", "Cpp/island-core/src/host.cpp", "Cpp/island-core/src/workbench_painter.h"}
	case strings.Contains(lowerCtx, "quota"):
		return []string{"Cpp/island-core/src/ai_quota.cpp", "Go/settings-center/ui/quota_now60.go", "Go/settings-center/ui/quota20.go"}
	}
	switch cat {
	case CategoryIPC:
		return []string{"Go/settings-center/ui/commands.go", "Go/settings-center/island/", "Cpp/island-core/src/model.cpp"}
	case CategoryPrefs:
		return []string{"Go/settings-center/prefs/"}
	case CategoryWidget:
		return []string{"Cpp/island-core/src/desktop_bridge.cpp", "Cpp/island-core/src/skia_widgets.cpp", "Go/settings-center/ui/desktop_apple.go"}
	case CategoryHotkey:
		return []string{"Go/settings-center/ui/hotkeys60.go", "Cpp/island-core/src/host.cpp"}
	default:
		return []string{"Go/settings-center/ui/root.go", "Cpp/island-core/src/model.cpp"}
	}
}

func summarizeVerdict(findings []DiagnosticFinding) string {
	crit, warn := 0, 0
	for _, f := range findings {
		switch f.Severity {
		case SeverityCritical:
			crit++
		case SeverityWarn:
			warn++
		}
	}
	if crit > 0 {
		return fmt.Sprintf("发现 %d 项严重异常、%d 项告警（首要问题：%s — %s）", crit, warn, findings[0].Code, findings[0].Title)
	}
	if warn > 0 {
		return fmt.Sprintf("发现 %d 项告警（首要问题：%s — %s）", warn, findings[0].Code, findings[0].Title)
	}
	return "未自动检出运行时错误，已抓取完整环境、操作轨迹与配置快照供排障分析"
}

func compactJSONOneLine(v any, maxBytes int) string {
	raw, err := json.Marshal(v)
	if err != nil {
		return RedactText(fmt.Sprintf("%v", v), maxBytes)
	}
	return RedactText(string(raw), maxBytes)
}

// FormatAIReportMarkdown 将结构化错误报告渲染为对人类与 AI 均高度友好的 Markdown 排障文档。
func FormatAIReportMarkdown(r AIErrorReport) string {
	var b strings.Builder
	fmt.Fprintf(&b, "# DotIsle 错误与诊断报告 (%s)\n\n", r.ReportID)
	fmt.Fprintf(&b, "> **自动诊断结论**: %s\n", r.Verdict)
	fmt.Fprintf(&b, "> **生成时间 (UTC)**: `%s` | **版本**: `v%s (%s)` | **系统**: `%s (%s)` | **已脱敏**: `%v`\n\n",
		r.GeneratedAt.UTC().Format(time.RFC3339), r.Environment.AppVersion, r.Environment.UpdateChannel,
		r.Environment.OSVersion, r.Environment.Arch, r.Redacted)

	// 0. 自动定位线索（AI 首屏直接阅读）
	b.WriteString("## 0. 自动定位线索 (AI Triage Findings)\n\n")
	if len(r.Findings) == 0 {
		b.WriteString("- 暂无自动检出的异常项（若为视觉/交互问题，请结合下方「用户操作轨迹」「当前界面状态」与「多屏/配置快照」定位）。\n\n")
	} else {
		b.WriteString("| 级别 | 错误码 | 子系统 | 摘要与证据 | 建议排查源码 |\n")
		b.WriteString("|---|---|---|---|---|\n")
		for _, f := range r.Findings {
			hints := "-"
			if len(f.SourceHints) > 0 {
				hints = "`" + strings.Join(f.SourceHints, "`, `") + "`"
			}
			ev := strings.ReplaceAll(f.Title+"；"+f.Evidence, "|", "\\|")
			ev = strings.ReplaceAll(ev, "\n", " ")
			fmt.Fprintf(&b, "| `%s` | `%s` | `%s` | %s | %s |\n", f.Severity, f.Code, f.Subsystem, ev, hints)
		}
		b.WriteString("\n")
	}

	// 1. 运行环境、进程状态与组件完整性
	b.WriteString("## 1. 运行环境与组件完整性\n\n")
	fmt.Fprintf(&b, "- **应用版本**: `DotIsle v%s` (`%s`)\n", r.Environment.AppVersion, r.Environment.UpdateChannel)
	fmt.Fprintf(&b, "- **操作系统**: `%s` (`%s`, `%d` CPU)\n", r.Environment.OSVersion, r.Environment.Arch, r.Environment.NumCPU)
	fmt.Fprintf(&b, "- **控制中心进程**: `%s` | Goroutines: `%d` | Heap: `%.1f MB` (Sys `%.1f MB`) | 运行时长: `%ds`\n",
		r.Environment.GoVersion, r.Environment.Goroutines, r.Environment.HeapAllocMB, r.Environment.HeapSysMB, r.Environment.UptimeSec)
	if r.Environment.DataDir != "" {
		fmt.Fprintf(&b, "- **数据目录 (已脱敏)**: `%s`\n", r.Environment.DataDir)
	}
	if inv := r.Environment.RuntimeInventory; inv.Checked {
		fmt.Fprintf(&b, "- **二进制完整性**: `%d/%d` 存在 | `RuntimeFiles.json`: `%v`", inv.PresentCount, inv.ExpectedCount, inv.HasInventory)
		if len(inv.Missing) > 0 {
			fmt.Fprintf(&b, " | **缺失**: `%s`", strings.Join(inv.Missing, ", "))
		}
		if len(inv.Unexpected) > 0 {
			fmt.Fprintf(&b, " | **异常残留**: `%s`", strings.Join(inv.Unexpected, ", "))
		}
		b.WriteString("\n")
	}
	if len(r.Displays) > 0 {
		fmt.Fprintf(&b, "- **显示器与 DPI (%d 块)**:\n", len(r.Displays))
		for i, d := range r.Displays {
			fmt.Fprintf(&b, "  - Display #%d: `%s`\n", i+1, compactJSONOneLine(d, 260))
		}
	}
	b.WriteString("\n")

	// 2. 当前控制中心界面与核心子系统状态
	b.WriteString("## 2. 当前界面与子系统状态\n\n")
	fmt.Fprintf(&b, "- **当前页面**: `%s` (page=`%d`, settingsTab=`%d`, islandTab=`%d/%d`, windowWidth=`%.0f`)\n",
		r.UIContext.PageName, r.UIContext.Page, r.UIContext.SettingsTab, r.UIContext.IslandBaseTab, r.UIContext.IslandAdvSubTab, r.UIContext.WindowWidth)
	fmt.Fprintf(&b, "- **外观与无障碍**: dark=`%v`, highContrast=`%v`, reducedMotion=`%v`, dynamicColor=`%v`, viewPanics=`%d`\n",
		r.UIContext.Dark, r.UIContext.HighContrast, r.UIContext.ReducedMotion, r.UIContext.DynamicColor, r.UIContext.ViewPanicCount)
	fmt.Fprintf(&b, "- **IPC 链路**: connected=`%v`, disconnects=`%d`, reconnects=`%d`, consecutiveFails=`%d`, lastPacketAgeMs=`%d`\n",
		r.ConnStatus.Connected, r.ConnStatus.DisconnectCount, r.ConnStatus.ReconnectCount, r.ConnStatus.ConsecutiveFails, r.UIContext.LastPacketAgeMs)
	if r.UIContext.LastToast != "" {
		fmt.Fprintf(&b, "- **最近界面提示 (Toast)**: `%s`\n", r.UIContext.LastToast)
	}
	if len(r.Subsystems) > 0 {
		if raw, err := json.MarshalIndent(r.Subsystems, "", "  "); err == nil {
			b.WriteString("\n```json\n")
			b.Write(raw)
			b.WriteString("\n```\n")
		}
	}
	b.WriteString("\n")

	// 3. 最近操作与 IPC 轨迹
	b.WriteString("## 3. 最近用户操作与 IPC 轨迹 (Breadcrumbs)\n\n")
	if len(r.Breadcrumbs) == 0 {
		b.WriteString("- 暂无轨迹记录。\n\n")
	} else {
		b.WriteString("```text\n")
		start := 0
		if len(r.Breadcrumbs) > 30 {
			start = len(r.Breadcrumbs) - 30
		}
		for _, bc := range r.Breadcrumbs[start:] {
			status := "OK"
			if !bc.OK {
				status = "FAIL"
			}
			line := fmt.Sprintf("#%02d %s [%-5s] %-4s %s", bc.Seq, bc.Timestamp.UTC().Format("15:04:05.000"), bc.Kind, status, bc.Target)
			if bc.Detail != "" {
				line += " | " + bc.Detail
			}
			b.WriteString(line + "\n")
		}
		b.WriteString("```\n\n")
	}

	// 4. 结构化错误事件与崩溃转储
	b.WriteString("## 4. 错误事件与崩溃转储\n\n")
	if len(r.GoErrors) == 0 && len(r.NativeErrors) == 0 && r.NativeLastError == "" && len(r.CrashDumps) == 0 {
		b.WriteString("- 本次运行未记录结构化错误或 `.dmp` 崩溃转储。\n\n")
	} else {
		if len(r.GoErrors) > 0 {
			b.WriteString("### 4.1 控制中心错误环 (Go ErrorRing)\n```text\n")
			for _, ev := range r.GoErrors {
				fmt.Fprintf(&b, "#%d %s [%s/%s] %s (ctx=%s, src=%s)\n",
					ev.Seq, ev.Timestamp.UTC().Format("15:04:05"), ev.Category, ev.Code, ev.Message, ev.Context, ev.Source)
			}
			b.WriteString("```\n\n")
		}
		if r.NativeLastError != "" || len(r.NativeErrors) > 0 {
			b.WriteString("### 4.2 C++ 内核错误 (LyricIsland.exe)\n")
			if r.NativeLastError != "" {
				fmt.Fprintf(&b, "- `lastError`: `%s`\n", r.NativeLastError)
			}
			if len(r.NativeErrSum) > 0 {
				fmt.Fprintf(&b, "- `errorSummary`: `%s`\n", compactJSONOneLine(r.NativeErrSum, 320))
			}
			if len(r.NativeErrors) > 0 {
				b.WriteString("```json\n")
				if raw, err := json.MarshalIndent(r.NativeErrors, "", "  "); err == nil {
					b.Write(raw)
					b.WriteString("\n")
				}
				b.WriteString("```\n")
			}
			b.WriteString("\n")
		}
		if len(r.CrashDumps) > 0 {
			b.WriteString("### 4.3 崩溃转储 (.dmp)\n")
			for _, d := range r.CrashDumps {
				fmt.Fprintf(&b, "- `%s` (%d bytes, `%s`, path=`%s`)\n", d.Name, d.SizeBytes, d.ModifiedAt.UTC().Format(time.RFC3339), d.Path)
			}
			b.WriteString("\n")
		}
	}

	// 5. 日志摘录
	b.WriteString("## 5. 日志摘录（已脱敏）\n\n")
	if len(r.LogTails) == 0 {
		b.WriteString("- 未发现本地日志文件。\n\n")
	} else {
		for _, lt := range r.LogTails {
			fmt.Fprintf(&b, "### %s (共 %d 行)\n", lt.File, lt.TotalLines)
			if len(lt.ErrorLines) > 0 {
				b.WriteString("**提取的异常/报错行:**\n```text\n")
				for _, line := range lt.ErrorLines {
					b.WriteString(line + "\n")
				}
				b.WriteString("```\n")
			}
			if len(lt.TailLines) > 0 {
				b.WriteString("**最近尾部日志:**\n```text\n")
				start := 0
				if len(lt.TailLines) > 15 {
					start = len(lt.TailLines) - 15
				}
				for _, line := range lt.TailLines[start:] {
					b.WriteString(line + "\n")
				}
				b.WriteString("```\n\n")
			}
		}
	}

	// 6. 关键配置快照（脱敏）
	if len(r.ConfigHighlight) > 0 {
		b.WriteString("## 6. 关键配置快照（已脱敏）\n\n```json\n")
		if raw, err := json.MarshalIndent(r.ConfigHighlight, "", "  "); err == nil {
			b.Write(raw)
			b.WriteString("\n")
		}
		b.WriteString("```\n")
	}

	return b.String()
}

// WriteErrorReportMarkdown 以原子写入方式把 Markdown 错误报告落盘到 dir，拒绝符号链接目录。
func WriteErrorReportMarkdown(dir string, report AIErrorReport) (string, error) {
	dir = strings.TrimSpace(dir)
	if dir == "" {
		return "", fmt.Errorf("error report output directory is empty")
	}
	if info, err := os.Lstat(dir); err == nil {
		if info.Mode()&os.ModeSymlink != 0 || !info.IsDir() {
			return "", fmt.Errorf("error report directory is invalid or symlink: %s", dir)
		}
	} else if !os.IsNotExist(err) {
		return "", err
	}
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return "", err
	}
	if info, err := os.Lstat(dir); err != nil {
		return "", err
	} else if info.Mode()&os.ModeSymlink != 0 || !info.IsDir() {
		return "", fmt.Errorf("error report directory is invalid or symlink: %s", dir)
	}

	ts := report.GeneratedAt.UTC().Format("20060102-150405")
	seq := bundleWriteSeq.Add(1)
	var suffixBytes [4]byte
	suffixHex := fmt.Sprintf("%08x", seq)
	if _, err := rand.Read(suffixBytes[:]); err == nil {
		suffixHex = hex.EncodeToString(suffixBytes[:])
	}
	target := filepath.Join(dir, fmt.Sprintf("dotisle-error-report-%s-%d-%s.md", ts, seq, suffixHex))
	tmp := target + ".tmp"
	content := []byte(FormatAIReportMarkdown(report))
	if err := os.WriteFile(tmp, content, 0o600); err != nil {
		return "", err
	}
	if err := os.Rename(tmp, target); err != nil {
		_ = os.Remove(tmp)
		return "", err
	}
	return target, nil
}
