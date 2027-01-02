// Native control center shell: adaptive sidebar, titlebar, header and scrolling pages.
package ui

import (
	"context"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"runtime/debug"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"dotisle/settings/diagnostics"
	"dotisle/settings/island"
	"dotisle/settings/localapi"
	"dotisle/settings/mailbox"
	"dotisle/settings/prefs"
	"github.com/egoist/mygo"
	"github.com/egoist/mygo/ui"
)

// 保留既有页面编号，供导航请求与搜索入口映射到控制中心当前页面。
var Pages = []string{"概览", "组件", "计时", "待办", "通知", "设置", "插件"}

// Pages60 为控制中心导航轨路由列表。
var Pages60 = []string{"概览", "灵动岛", "专注待办", "桌面组件", "通用设置", "AI 额度", "智能邮箱", "喝水提醒", "久坐提醒", "日历同步", "扩展模块"}

const (
	PageHome = iota
	PageWidgets
	PageFocus
	PageTodos
	PageNotifications
	PageSettings
	PagePlugins
	PageOverview60
	PageIsland60
	PageFocus60
	PageQuota60
	PageMail60
	PageHydration60
	PageSedentary60
	PageCalendar60
	PageModules60
	PageShelf60
)

// TODO(mygo 1.0): a ui.ScrollState is made with ui.NewScrollState() and bound with .TrackScroll(state); read its X(), Y(), MaxX() and MaxY(), and scroll with state.ScrollTo(x, y) (math.MaxFloat32 is the end)
// App is the whole control center state; the view reads it, click handlers and
// the island pump mutate it on the main thread through Window.Update.
type App struct {
	mailOtpEnabled      atomic.Bool
	mailNotifyMuted     atomic.Bool
	mailPollGate        mailbox.PollGate
	mailCancelMu        sync.Mutex
	mailCancel          context.CancelFunc
	mail                mailState
	mailOpen            bool
	calendarForm        calendarFormState
	quotaSources        quotaSourcePanel
	quotaLoginMu        sync.Mutex
	quotaLoginCancel    context.CancelFunc
	quotaLoginGen       uint64
	Prefs               prefs.Preferences
	PrefsReadOnly       bool
	PrefsLoadErr        error
	Data                string
	StartupRecovery     prefs.MigrationRecoveryResult
	StartupRecoveryErr  error
	State               map[string]any
	packetAt            time.Time
	Connected           bool
	ConnErr             string
	ConnErrDetail       *diagnostics.ConnErrorInfo
	ConnTracker         *diagnostics.ConnStatusTracker
	ErrorRing           *diagnostics.ErrorRingBuffer
	Breadcrumbs         *diagnostics.BreadcrumbRing
	startedAt           time.Time
	diagMu              sync.RWMutex
	diagVersion         string
	diagConfigSnap      map[string]any
	diagPrefsSnap       map[string]any
	diagPrefsStatus     diagnostics.PrefsDiagStatus
	CrashCircuitOpen    bool
	CrashBundlePath     string
	RecoveryNotice      string
	diagCircuitOpen     bool
	diagCrashBundlePath string
	diagRecoveryNotice  string
	Page                int
	SettingsTab         uint8
	settingsPanel       settingsPanelState
	general60           generalSettingsState60
	hotkeys60           hotkeyPanelState60
	musicStage          musicStage60
	IslandTab           uint8
	Scroll              [20]ui.ScrollState
	contentH            [20]float32 // measured page content height, drives the scroll bounds
	Palette             Palette
	Win                 *mygo.Window
	ShowCenter          func() // Restores the resident window or recreates it after idle release.
	OnLaunchCore        func() error
	OnReconnect         func()
	OnExportDiagnostics func() (string, error)
	asyncRequests       atomic.Int32
	layout              prefs.CenterLayout
	layoutLoaded        bool
	clickGuard          *clickRefreshGuard

	pluginImporting   bool
	extensionPending  map[string]bool
	notificationIcons notificationIconCache

	// 当前控制中心界面标记，供未完成迁移的调用方读取。
	Shell60                   bool
	focusView60               int
	todoFilter60              int
	focusTaskID60             string
	todoDraft60               string
	shelfTab60                int    // 暂存架与剪贴板工作台分段: 0=文件暂存架, 1=剪贴板历史, 2=通知收件箱
	shelfConfigOpen60         bool   // 是否展开底部/顶部参数配置抽屉
	shelfPathDraft60          string // 快速添加本地文件路径输入框
	clipSearch60              string // 剪贴板关键词搜索
	clipSearchSig60           *ui.Signal[string]
	clipKindFilter60          int             // 剪贴板类型筛选: 0=全部, 1=文本, 2=图片, 3=文件, 4=已置顶
	clipExpanded60            map[string]bool // 剪贴板长文本展开态（按条目 ID 记录）
	inboxFilter60             int             // 通知收件箱筛选: 0=全部, 1=未读, 2=验证码
	inboxClearAt60            time.Time
	quotaSearch60             string
	quotaSubPage60            int // quotaViewNow, quotaViewSources, quotaViewTrend
	quotaSpan60               int // 0=6小时, 1=24小时(默认), 2=7天, 3=30天
	quotaSpanPicked60         bool
	quotaTrendProvider60      string // 用量趋势页当前筛选的服务商（空串=全部）
	quotaRemove60             string // 已点过一次「移除」的来源
	quotaOffsetSec60          int64  // 时间轴水平拖动偏移秒数（正=看未来, 负=看过去）
	quotaDragActive60         bool
	quotaOvDrag60             bool
	quotaDragStartX60         float32
	quotaDragBaseOff60        int64
	islandPreview60           int
	islandBaseTab             int // 灵动岛统一工作台分段 Tab: 0=外观与模块, 1=空闲常驻条, 2=多屏与交互, 3=材质与光效
	islandAdvSubTab           int // base 2: 0=交互, 1=常驻显示; base 3 与动效页: 1=展开细节
	islandReveal60            bool
	appearanceWidthExpanded60 bool
	persistentWidgetsOpen60   bool
	persistentDetailsOpen60   bool
	interactionMoreOpen60     bool
	notifFilterOpen60         bool
	activePreset20            string
	modulesFilter20           int // 扩展模块中心分类筛选: 0=全部, 1=影音与系统, 2=效率与桌面, 3=连接与智能, 4=健康与生态
	nativeIslandPreview60     nativeIslandPreview60
	islandModuleDrag60        islandModuleDrag60
	islandModuleDragSig60     *ui.Signal[islandModuleDrag60]
	islandDraft               islandDraft60
	islandApplyDone           chan struct{}
	usage60                   usageTracker60
	workflowEdit60            workflowEdit60
	calendarMonthOffset60     int
	guideCollapsed60          bool   // 新手交互速查卡是否折叠（Issue #30 痛点优化）
	topSearchQuery20          string // 全局实时搜索词
	sidebarFolded20           bool   // the user folded the sidebar to its icon rail
	shellW60                  float32
	islandAsideShown          bool // the island preview is pinned beside the settings
	widgetSplit60             bool // the widget page is wide enough for its two-column layout
	widgetAsideShown          bool // the widget inspector is pinned beside the gallery
	widgetInspectorH          float32
	notifTab60                int  // 通知页分段: 0=通知记录, 1=收件箱
	widgetGlassExpanded       bool // 小组件页高级光学与网格参数是否展开（默认折叠为单行摘要条）

	todoDialog           bool
	editTodoID           string
	todoEditID60         string
	todoEditDraft60      string
	todoDraftSig60       *ui.Signal[string]
	todoEditDraftSig60   *ui.Signal[string]
	todoInputFocused60   bool
	retainDisabledPage60 int
	lastPending          string

	// Focus page extras (workflow editor lives in the Go front-end draft).
	workflowDraftError string

	// Widgets page: per-kind size choices (model.widget_sizes), default medium.
	widgetSizes         map[string]string
	progressPreview     progressPreviewState
	gestureTutorial     *gestureTutorial
	tutorialRequired    bool
	curveDraft          *motionCurveDraft
	widgetEditor        *widgetEditorState
	widgetExamples      *App
	widgetLibrary       *widgetLibraryState
	widgetModeTab       int // 桌面小组件页模式切换: 0=组件库, 1=桌搭方案, 2=点屿组件工坊(AI)
	widgetStudio        *widgetStudioUIState
	localFoldersPending bool
	startupWidgetsOff   bool
	reminderFields      [4]leafEditField

	// Open color picker dialog and the toast message (fresh for a few seconds).
	picker             *pickerState
	toast              string
	toastAt            time.Time
	onCommand          func(name string, value any)                         // 仅用于无窗口单元测试拦截设置变更指令
	onRequest          func(name string, value any) (map[string]any, error) // 单元测试模拟原生应答
	onAsyncRequest     func(name string, value any) (map[string]any, error) // 仅用于单元测试拦截异步 island.Request 调用
	onApplyAsync       func(fn func())                                      // 仅用于无窗口单元测试同步/自定义派发 UI 回调
	onAsyncPanicLog    func(summary string)                                 // 可选自定义 panic 日志注入（便于测试隔离与断言）
	frameNow           time.Time
	contentMounted     bool
	lastPacketDigest60 string
	lastPacketPage60   int

	// Dialog switches owned by the page layer.
	showQuickReminder   bool
	showRuleDialog      bool
	showSponsorDialog   bool
	showOfflineRecovery bool
	ruleEditID          string
	fontPicker          *fontPickerState
	EnableCityPrompt    bool
	centerVisible       bool
	dirtyWhileHidden    bool
	cityPromptAsked     bool
	cityPrompt          *cityPromptState
	wechatWarning       *wechatWarning
	backup              backupPanelState
	updateNotes         *updateNotes
	notesCheckedVersion string
	updateReviewLoading bool
	updateDownloading   bool

	// Command palette (Ctrl+K).
	paletteOpen     bool
	paletteQuery    string
	paletteSelected int

	// Opening wordmark cover (brand_signature), started when the window shows.
	signatureStart          time.Time
	signaturePending        bool
	openingCanvas           *ui.Canvas
	openingMatrix           *openingMatrixCache
	openingLightValid       bool
	openingLightDark        bool
	openingLightBase        uint32
	openingLightAccent      uint32
	openingLightProg        float32
	startupSettingsLoaded   bool
	startupSignatureEnabled bool
	backdropWindow          uintptr
	backdropDark            bool
	backdropChecked         bool
	backdropMica            bool
}

// scrollY is the current page's scroll offset (gallery culling).
func (a *App) scrollY() float32 {
	a.ensureScrollsInit()
	return ensureScroll(&a.Scroll[a.centerPage()]).Y()
}

// traceEvent appends one debug line when DOTISLE_TRACE_UI is set.
func traceEvent(format string, args ...any) {
	if os.Getenv("DOTISLE_TRACE_UI") == "" {
		return
	}
	path := os.Getenv("TEMP") + string(os.PathSeparator) + "ui-trace.txt"
	f, err := os.OpenFile(path, os.O_CREATE|os.O_APPEND|os.O_WRONLY, 0o644)
	if err != nil {
		return
	}
	fmt.Fprintf(f, format+"\n", args...)
	_ = f.Close()
}

// traceFrame appends one line per view build when DOTISLE_TRACE_UI is set.
func traceFrame(w, h float32, page int) {
	if os.Getenv("DOTISLE_TRACE_UI") == "" {
		return
	}
	path := os.Getenv("TEMP") + string(os.PathSeparator) + "ui-trace.txt"
	f, err := os.OpenFile(path, os.O_CREATE|os.O_APPEND|os.O_WRONLY, 0o644)
	if err != nil {
		return
	}
	fmt.Fprintf(f, "frame w=%v h=%v page=%d\n", w, h, page)
	_ = f.Close()
}

// logPanic writes a view-build panic to a file in the temp dir.
func logPanic(r any) {
	msg := fmt.Sprintf("view panic: %v\n", r)
	path := os.Getenv("TEMP") + string(os.PathSeparator) + "view-panic.txt"
	if f, err := os.OpenFile(path, os.O_CREATE|os.O_APPEND|os.O_WRONLY, 0o644); err == nil {
		_, _ = f.WriteString(msg)
		_ = f.Close()
	}
}

// logAsyncPanic records a sanitized recovered background goroutine panic either
// via the injected logger or into the app's user-isolated, size-bounded log file.
func (a *App) logAsyncPanic(r any, stack []byte) {
	msg := formatAsyncPanicSummary(r, stack)
	if a != nil && a.onAsyncPanicLog != nil {
		a.onAsyncPanicLog(msg)
		return
	}
	traceEvent("async panic: %s", sanitizeAsyncPanicValue(r))
	dataDir := ""
	if a != nil {
		dataDir = a.Data
	}
	_ = appendBoundedAsyncPanicLog(asyncPanicLogPath(dataDir), msg, asyncPanicLogMaxBytes)
}

// applyPendingPage routes the island's pendingPage request, exactly like
// native_sync.rs: timers→Focus, island→Settings tab128, and pageSeen ack.
func (a *App) applyPendingPage() {
	page, _ := a.State["pendingPage"].(string)
	if strings.TrimSpace(page) == "" {
		a.lastPending = ""
		return
	}
	// Another portable runtime can share the default pipe. Never follow its page
	// requests; the pump stops a mismatched center, and this keeps one late packet
	// from flashing a window in the meantime.
	if dir, _ := a.State["dataDirectory"].(string); dir != "" && !island.SameDataDir(dir, a.Data) {
		return
	}
	requestKey := page
	if requestID, ok := a.State["pendingRequestId"]; ok {
		requestKey = fmt.Sprintf("%s/%v", page, requestID)
	}
	if requestKey == a.lastPending {
		return
	}
	a.lastPending = requestKey
	target, ok := localapi.ResolvePendingPage(page)
	if !ok {
		target = ""
	}
	switch target {
	case localapi.PendingPageFocus:
		a.navigate(PageFocus60)
	case localapi.PendingPageTodos:
		a.todoFilter60 = 0
		a.navigate(PageFocus60)
	case localapi.PendingPageOverview:
		a.navigate(a.overviewLandingPage())
	case localapi.PendingPageGestureTutorial:
		a.forceGestureTutorial()
	case localapi.PendingPagePlugins:
		a.navigate(PagePlugins)
	case localapi.PendingPageExtensions:
		a.openSettings(tabExtensions)
	case localapi.PendingPageQuota:
		a.navigate(PageQuota60)
	case localapi.PendingPageMail:
		a.navigate(PageMail60)
	case localapi.PendingPageCalendar:
		a.navigate(PageCalendar60)
	case localapi.PendingPageHydration:
		a.navigate(PageHydration60)
	case localapi.PendingPageSedentary:
		a.navigate(PageSedentary60)
	case localapi.PendingPageWidgets:
		a.navigate(PageWidgets)
	case localapi.PendingPageNotifications:
		a.navigate(PageNotifications)
	case localapi.PendingPageIsland:
		a.navigate(PageIsland60)
	case localapi.PendingPageLayout:
		a.openUnifiedIslandSetting(tabIslandProgressStyles)
	case localapi.PendingPageMusic:
		a.openSettings(241)
	case localapi.PendingPageAbout:
		a.openSettings(3)
	case localapi.PendingPageSettings:
		a.openSettings(TabRoot)
	default:
		a.navigate(a.overviewLandingPage())
	}
	if a.ShowCenter != nil {
		a.ShowCenter()
	}
	if request, ok := a.State["pendingCenterAction"].(map[string]any); ok {
		id := stateString(request, "", "id")
		switch stateString(request, "", "action") {
		case "todoEdit":
			a.openTodoDialog(id)
		case "widgetConfigure":
			a.openWidgetEditor(id)
		case "updateReview":
			a.openUpdateReview()
		}
	}
	a.command("pageSeen", map[string]any{"requestId": a.State["pendingRequestId"]})
}

// ApplyPacket installs one island snapshot; called on the main thread by the pump.
// It must invalidate: a packet alone gives mygo nothing to redraw, so without
// Refresh the UI keeps showing the pre-packet values until the next input event.
// A nil state (transient pipe failure) keeps the last good snapshot instead of
// flashing the whole UI back to defaults until the stream recovers.
func (a *App) ensureDiagnostics() {
	if a.ConnTracker == nil {
		a.ConnTracker = diagnostics.NewConnStatusTracker()
	}
	if a.ErrorRing == nil {
		a.ErrorRing = diagnostics.NewErrorRingBuffer(64)
	}
	if a.Breadcrumbs == nil {
		a.Breadcrumbs = diagnostics.NewBreadcrumbRing(48)
	}
	if a.startedAt.IsZero() {
		a.startedAt = time.Now()
	}
}

// recordBreadcrumb 记录一条脱敏的交互/路由/IPC 轨迹，用于错误报告还原复现路径。
func (a *App) recordBreadcrumb(kind, target, detail string, ok bool) {
	if a == nil {
		return
	}
	a.ensureDiagnostics()
	a.Breadcrumbs.Push(kind, target, detail, ok, time.Now())
}

// RecordRuntimeError appends a structured error event into the control center's
// bounded error ring buffer for diagnostics queries and bundle exports.
func (a *App) RecordRuntimeError(category diagnostics.ErrorCategory, code, message, ctx string) {
	a.ensureDiagnostics()
	a.ErrorRing.Push(category, code, message, ctx, "settings-center", time.Now())
	a.Breadcrumbs.Push("error", code, fmt.Sprintf("%s: %s", ctx, message), false, time.Now())
}

// ConnErrorStatus returns a thread-safe snapshot of IPC connection health and
// retained structured disconnection details.
func (a *App) ConnErrorStatus() diagnostics.ConnStatusSnapshot {
	a.ensureDiagnostics()
	return a.ConnTracker.Snapshot()
}

// SyncPrefsDiagnostics snapshots preferences health (read-only/corrupt state and
// backup path) into the thread-safe diagnostics cache.
func (a *App) SyncPrefsDiagnostics() {
	path, _, _ := prefs.Paths(a.Data)
	st := diagnostics.PrefsDiagStatus{
		ReadOnly: a.PrefsReadOnly,
		Corrupt:  prefs.IsCorrupt(path),
	}
	if a.PrefsLoadErr != nil {
		st.LoadError = a.PrefsLoadErr.Error()
	}
	if cs, ok := prefs.GetCorruptState(path); ok {
		st.Corrupt = true
		if st.LoadError == "" {
			st.LoadError = cs.Reason
		}
		st.BackupPath = cs.BackupPath
	}
	prefsSnap := map[string]any{
		"schema":             a.Prefs.Schema,
		"dark":               a.Prefs.Dark,
		"monet":              a.Prefs.Monet,
		"translation":        a.Prefs.Translation,
		"wordHighlight":      a.Prefs.WordHighlight,
		"online":             a.Prefs.Online,
		"includeBrowser":     a.Prefs.IncludeBrowser,
		"offsetMs":           a.Prefs.OffsetMs,
		"reducedMotion":      a.Prefs.ReducedMotion,
		"island":             a.Prefs.Island,
		"alwaysOnTop":        a.Prefs.AlwaysOnTop,
		"reminderSound":      a.Prefs.ReminderSound,
		"mailNotifyMuted":    a.Prefs.MailNotifyMuted,
		"controlCenterTheme": a.Prefs.ControlCenterTheme,
		"fontScope":          a.Prefs.FontScope,
	}
	a.syncMailNotifyPref()
	a.diagMu.Lock()
	a.diagPrefsStatus = st
	a.diagPrefsSnap = prefsSnap
	a.diagMu.Unlock()
}

func diagnosticLogFiles(dataDir string) []string {
	seen := map[string]bool{}
	var files []string
	add := func(path string) {
		path = strings.TrimSpace(path)
		if path == "" || seen[path] {
			return
		}
		info, err := os.Stat(path)
		if err != nil || info.IsDir() {
			return
		}
		seen[path] = true
		files = append(files, path)
	}
	add(asyncPanicLogPath(dataDir))
	if tmp := strings.TrimSpace(os.Getenv("TEMP")); tmp != "" {
		add(filepath.Join(tmp, "view-panic.txt"))
	}
	if dir := strings.TrimSpace(dataDir); dir != "" {
		logsDir := filepath.Join(dir, "logs")
		if entries, err := os.ReadDir(logsDir); err == nil {
			for _, entry := range entries {
				if entry.IsDir() {
					continue
				}
				name := strings.ToLower(entry.Name())
				if strings.HasSuffix(name, ".log") || strings.HasSuffix(name, ".txt") {
					add(filepath.Join(logsDir, entry.Name()))
				}
			}
		}
	}
	return files
}

func (a *App) nativeDiagnosticsSnapshot(connected bool) map[string]any {
	if a == nil {
		return nil
	}
	if !connected && a.onAsyncRequest == nil {
		return nil
	}
	reply, err := a.requestIslandAsync("collectLogs", map[string]any{})
	if err != nil || reply == nil {
		return nil
	}
	if diag, ok := reply["diagnostics"].(map[string]any); ok {
		return diag
	}
	return nil
}

// ApplyCrashRecoveryState records crash recovery / circuit breaker status so the
// settings center stays alive and includes crash metadata in offline diagnostics.
func (a *App) ApplyCrashRecoveryState(circuitOpen bool, bundlePath, notice string) {
	a.ensureDiagnostics()
	a.CrashCircuitOpen = circuitOpen
	if bundlePath != "" {
		a.CrashBundlePath = bundlePath
	}
	if notice != "" {
		a.RecoveryNotice = notice
	}
	a.diagMu.Lock()
	a.diagCircuitOpen = circuitOpen
	if bundlePath != "" {
		a.diagCrashBundlePath = bundlePath
	}
	if notice != "" {
		a.diagRecoveryNotice = notice
	}
	a.diagMu.Unlock()
	if notice != "" {
		code := "ISLAND_CRASH_RECOVERY"
		if circuitOpen {
			code = "ISLAND_CRASH_CIRCUIT_OPEN"
		}
		a.ErrorRing.Push(diagnostics.CategoryIPC, code, notice, bundlePath, "crash-recovery", time.Now())
	}
}

// ExportOfflineDiagnostics exports a redacted diagnostic bundle directly to
// <Data>/Diagnostics without requiring a live LyricIsland.exe IPC connection.
func (a *App) ExportOfflineDiagnostics(format string) (string, error) {
	if strings.TrimSpace(a.Data) == "" {
		return "", errors.New("data directory is empty")
	}
	if strings.TrimSpace(format) == "" {
		format = "zip"
	}
	bundle := a.BuildDiagnosticBundle()
	return diagnostics.WriteBundleToFile(filepath.Join(a.Data, "Diagnostics"), format, bundle)
}

// BuildDiagnosticBundle builds a redacted diagnostic bundle safe to serve from
// localapi or export to JSON/ZIP on any goroutine, including when LyricIsland.exe
// is offline or in crash circuit-open state.
func (a *App) BuildDiagnosticBundle() diagnostics.DiagnosticBundle {
	a.ensureDiagnostics()
	a.diagMu.RLock()
	ver := a.diagVersion
	cfgSnap := a.diagConfigSnap
	prefsSnap := a.diagPrefsSnap
	prefsStatus := a.diagPrefsStatus
	circuitOpen := a.diagCircuitOpen
	crashBundle := a.diagCrashBundlePath
	recoveryNotice := a.diagRecoveryNotice
	a.diagMu.RUnlock()

	connSnap := a.ConnTracker.Snapshot()
	var nativeDiag map[string]any
	if connSnap.Connected && !circuitOpen {
		nativeDiag = a.nativeDiagnosticsSnapshot(connSnap.Connected)
	}
	if circuitOpen || crashBundle != "" || recoveryNotice != "" {
		merged := map[string]any{}
		for k, v := range nativeDiag {
			merged[k] = v
		}
		merged["crashRecovery"] = map[string]any{
			"circuitOpen":     circuitOpen,
			"crashBundlePath": diagnostics.RedactText(crashBundle, 512),
			"recoveryNotice":  diagnostics.RedactText(recoveryNotice, 512),
		}
		nativeDiag = merged
	}

	return diagnostics.BuildBundle(diagnostics.BundleInput{
		AppVersion:        ver,
		DataDir:           a.Data,
		Now:               time.Now().UTC(),
		Offline:           !connSnap.Connected,
		ConnStatus:        connSnap,
		PrefsStatus:       prefsStatus,
		ConfigSnapshot:    cfgSnap,
		PrefsSnapshot:     prefsSnap,
		NativeDiagnostics: nativeDiag,
		ErrorRing:         a.ErrorRing.Snapshot(),
		LogFiles:          diagnosticLogFiles(a.Data),
	})
}

func (a *App) ApplyPacket(state map[string]any, connected bool, connErr string) {
	a.ApplyPacketWithError(state, connected, connErr, nil)
}

// ApplyPacketWithError installs one island snapshot along with structured
// disconnection metadata when IPC fails.
func (a *App) ApplyPacketWithError(state map[string]any, connected bool, connErr string, detail *diagnostics.ConnErrorInfo) {
	a.ensureDiagnostics()
	now := time.Now()
	if state != nil {
		a.State = state
		a.usage60.observe(state, now)
		// Keep native-backed E draft fields on the live snapshot unless the user
		// edited them; this covers external settings edits and reconnects.
		if a.islandDraft.loaded {
			a.syncIslandNative60(&a.islandDraft)
		}
		// native_sync.rs routes pendingPage on every snapshot; without this call the
		// island's "open this page" request (main.rs:1152, published as pendingPage and
		// cleared after the reply) never navigates, so the tray/CLI wake-up was a no-op.
		if enabled, ok := state["islandEnabled"].(bool); ok {
			a.Prefs.Island = enabled
		}
		a.syncExtensionPages()
		a.applyPendingPage()
		a.syncGesturePractice(state)

		ver := stateString(state, "", "version")
		rawSettings, _ := state["settings"].(map[string]any)
		a.diagMu.Lock()
		if ver != "" {
			a.diagVersion = ver
		}
		if rawSettings != nil {
			a.diagConfigSnap = diagnostics.RedactMap(rawSettings)
		}
		a.diagMu.Unlock()
	}
	wasConnected := a.Connected
	a.Connected = connected
	a.mailOtpEnabled.Store(connected && a.extensionEnabled(PageMail60) && a.settings()["VerificationCodeEnabled"] != false && a.settings()["PauseNotifications"] != true && a.State["sessionLocked"] != true)
	a.syncMailRuntime(connected)
	a.ConnErr = connErr
	if connected && connErr == "" {
		if !wasConnected {
			a.recordBreadcrumb("conn", "ipc-connected", "内核已连接", true)
		}
		a.ConnTracker.RecordConnected(now)
		a.ConnErrDetail = nil
	} else if connErr != "" || detail != nil {
		var info diagnostics.ConnErrorInfo
		if detail != nil {
			info = *detail
		} else {
			info = diagnostics.ClassifyConnError(errors.New(connErr), "state", "packet", now)
		}
		recorded := a.ConnTracker.RecordFailure(info)
		a.ConnErrDetail = &recorded
		a.ErrorRing.Push(diagnostics.CategoryIPC, recorded.Code, recorded.Reason, recorded.Context, "island-pump", now)
		if wasConnected || recorded.ConsecutiveFails == 1 {
			a.recordBreadcrumb("conn", recorded.Code, recorded.Reason, false)
		}
	}
	a.packetAt = now
	if a.shouldRefreshForPacket(state, connected, connErr) {
		a.Refresh()
	}
	if connErr != lastTracedErr {
		lastTracedErr = connErr
		motion, _ := a.settings()["Motion"].(map[string]any)
		spring, _ := motion["Spring"].(map[string]any)
		traceEvent("packet conn=%v err=%q dur=%v mass=%v motionRaw=%v massRaw=%v",
			connected, connErr, a.islandFloat("MotionDuration", 480),
			a.islandFloat("SpringMass", 0.8), motion["Duration"], spring["Mass"])
	}
}

var lastTracedErr = "\x00first"

func (a *App) trackTitle() string {
	return stateString(a.State, "此刻，留一点空白", "title")
}

func (a *App) trackArtist() string {
	return stateString(a.State, "打开音乐播放器，点屿会自动连接", "artist")
}

func (a *App) playing() bool {
	return stateBool(a.State, "isPlaying")
}

// islandSuppressedByFullscreen reports whether the island is temporarily hidden
// by fullscreen do-not-disturb suppression, distinct from the user's master switch.
func (a *App) islandSuppressedByFullscreen() bool {
	if v, ok := a.State["suppressedByFullscreen"].(bool); ok {
		return v
	}
	if v, ok := a.State["fullscreenSuppressed"].(bool); ok {
		return v
	}
	return false
}

// islandMasterEnabled returns the user's master island switch (enabled),
// decoupled from transient fullscreen suppression and runtime window visibility.
func (a *App) islandMasterEnabled() bool {
	if enabled, ok := a.State["islandEnabled"].(bool); ok {
		return enabled
	}
	if a.State != nil {
		if visible, ok := a.State["islandVisible"].(bool); ok {
			if !visible && a.islandSuppressedByFullscreen() {
				return a.Prefs.Island
			}
			return visible
		}
	}
	return a.Prefs.Island
}

// isCenterHidden 报告常驻控制中心窗口当前是否处于托盘隐藏态。
// 无窗口或未绑定 ShowCenter 的无头测试环境不视为隐藏态。
func (a *App) isCenterHidden() bool {
	return a != nil && a.Win != nil && a.ShowCenter != nil && !a.centerVisible
}

// Refresh only queues a frame for a visible visit, never for the tray host.
func (a *App) Refresh() {
	if a.isCenterHidden() {
		a.dirtyWhileHidden = true
		return
	}
	a.requestRebuild()
	if a.Win != nil && (a.centerVisible || a.ShowCenter == nil) {
		a.Win.Invalidate()
	}
}

// applyAsync completes a request on the UI thread even if the window was released.
func (a *App) applyAsync(fn func()) {
	if fn == nil {
		return
	}
	if a.onApplyAsync != nil {
		a.onApplyAsync(func() {
			fn()
			a.Refresh()
		})
		return
	}
	mygo.RunOnMain(func() {
		fn()
		a.Refresh()
	})
}

// applyAsyncQuiet 在 UI 主线程执行回调但不触发整页树重建（用于灵动岛实时预览等局部信号更新，避免连带重建整页）。
func (a *App) applyAsyncQuiet(fn func()) {
	if fn == nil {
		return
	}
	if a.onApplyAsync != nil {
		a.onApplyAsync(fn)
		return
	}
	mygo.RunOnMain(func() {
		fn()
		if a.Win != nil && (a.centerVisible || a.ShowCenter == nil) {
			a.Win.Invalidate()
		}
	})
}

func (a *App) dispatchAsyncPanic(r any, callbacks []func(any)) {
	hasCallback := false
	for _, cb := range callbacks {
		if cb != nil {
			hasCallback = true
			break
		}
	}
	if !hasCallback {
		if a.Win == nil && a.onApplyAsync == nil {
			return
		}
		a.applyAsync(func() {
			a.pushToast("后台任务发生异常，已自动恢复")
		})
		return
	}
	a.applyAsync(func() {
		for _, cb := range callbacks {
			if cb != nil {
				cb(r)
			}
		}
	})
}

func (a *App) requestIslandAsync(name string, value any) (map[string]any, error) {
	if a != nil && a.onAsyncRequest != nil {
		return a.onAsyncRequest(name, value)
	}
	return island.Request(name, value)
}

func (a *App) startAsync(fn func(), onPanic ...func(any)) {
	if fn == nil {
		return
	}
	a.asyncRequests.Add(1)
	go func() {
		defer a.asyncRequests.Add(-1)
		defer func() {
			if r := recover(); r != nil {
				a.logAsyncPanic(r, debug.Stack())
				a.dispatchAsyncPanic(r, onPanic)
			}
		}()
		fn()
	}()
}

func (a *App) settings() map[string]any {
	if a.State == nil {
		return map[string]any{}
	}
	if s, ok := a.State["settings"].(map[string]any); ok {
		return s
	}
	return map[string]any{}
}

func (a *App) setStateSettings(settings map[string]any) {
	if a.State == nil {
		a.State = map[string]any{}
	}
	a.State["settings"] = prefs.NormalizeSyncedSettingsMap(settings)
}

func (a *App) pref(key string) any { return a.settings()[key] }

func (a *App) overviewLandingPage() int {
	return PageIsland60
}

// navigate switches the top-level page (Action::Navigate).
func (a *App) navigate(page int) {
	if !a.extensionEnabled(page) || page == PageHome || page == PageOverview60 {
		page = a.overviewLandingPage()
	}
	if page == PageSettings {
		a.openSettings(TabRoot)
		return
	}
	if page == PagePlugins {
		a.openSettings(tabExtensions)
		return
	}
	traceEvent("navigate -> %d", page)
	if page != a.Page {
		a.retainDisabledPage60 = 0
		a.dismissPageDialogs60()
		title, _ := a.title60(page)
		a.recordBreadcrumb("nav", title, fmt.Sprintf("page=%d", page), true)
	}
	if a.Page == PageSettings {
		a.settingsPanel = settingsPanelState{}
	}
	a.Page = page
	a.requestRebuild()
}

func (a *App) dismissPageDialogs60() {
	a.quotaRemove60, a.calendarForm.removing = "", ""
	a.todoEditID60, a.todoEditDraft60 = "", ""
	a.todoInputFocused60 = false
	if a.todoEditDraftSig60 != nil {
		a.todoEditDraftSig60.Set("")
	}
	a.musicStage.playing = false
	a.musicStage.start = time.Time{}
	if a.cityPrompt != nil && !a.cityPrompt.saving {
		a.cityPrompt = nil
	}
	a.islandModuleDrag60 = islandModuleDrag60{}
	if a.islandModuleDragSig60 != nil {
		a.islandModuleDragSig60.Set(a.islandModuleDrag60)
	}
	if a.workflowEdit60.timer != nil {
		a.closeWorkflow60()
	}
	focusDialog.workflowReturn = fdNone
	fdClose()
}

// The main window owns a single settings panel. Generic open requests bring
// the existing panel back without losing its route, search or scroll position.
func (a *App) openSettings(tab uint8) {
	if tab == tabShelfClipboardInbox {
		if !a.hubModuleEnabled("shelf") {
			a.navigate(PageModules60)
			return
		}
		a.shelfConfigOpen60 = true
		a.navigate(PageShelf60)
		return
	}
	a.paletteOpen = false
	if a.Page == PageSettings && tab == TabRoot {
		a.requestRebuild()
		return
	}
	if a.Page != PageSettings {
		a.dismissPageDialogs60()
	}
	_, section := settingLocation(settingLeaf(tab))
	tab = section.tab
	if a.SettingsTab != tab {
		ensureScroll(&a.Scroll[PageSettings]).ScrollTo(0, 0)
	}
	if a.Page != PageSettings {
		a.settingsPanel = settingsPanelState{
			returnPage: a.Page,
		}
	}
	a.Page, a.SettingsTab = PageSettings, tab
	if tab >= TabIslandFirst && tab <= TabIslandLast {
		a.IslandTab = tab - TabIslandFirst
	}
	a.requestRebuild()
}

func (a *App) toggleDark() {
	before := a.Prefs
	a.Prefs.Dark = !resolveSettingsDark(&a.Prefs, a.settings(), a.State["settingsDark"])
	// config.rs validate_setting only accepts "System"/"Light"/"Dark" strings for
	// SettingsTheme; a structured value is rejected and the island keeps the old theme.
	theme := "Light"
	if a.Prefs.Dark {
		theme = "Dark"
	}
	a.Prefs.ThemeMode = theme
	if !a.savePrefs() {
		a.Prefs = before
		return
	}
	a.refreshVisibleWidgetPreviews()
	a.pushNative("SettingsTheme", theme)
}

func (a *App) savePrefs() bool {
	if a.PrefsReadOnly {
		msg := "偏好文件异常，原文件已保留（只读保护）"
		if a.PrefsLoadErr != nil {
			msg = a.PrefsLoadErr.Error()
		}
		a.RecordRuntimeError(diagnostics.CategoryPrefs, "PREFS_READONLY_BLOCKED", msg, "savePrefs")
		a.SyncPrefsDiagnostics()
		a.pushToast("偏好保存失败：" + msg)
		return false
	}
	if err := a.savePrefsErr(); err != nil {
		a.RecordRuntimeError(diagnostics.CategoryPrefs, "PREFS_SAVE_FAILED", err.Error(), "savePrefs")
		a.SyncPrefsDiagnostics()
		a.pushToast("偏好保存失败：" + err.Error())
		return false
	}
	a.SyncPrefsDiagnostics()
	return true
}

func (a *App) syncMailNotifyPref() {
	if a == nil {
		return
	}
	a.mailNotifyMuted.Store(a.Prefs.MailNotifyMuted)
}

func (a *App) setMailNotifyMuted(muted bool) {
	if a == nil {
		return
	}
	prev := a.Prefs.MailNotifyMuted
	a.Prefs.MailNotifyMuted = muted
	if !a.savePrefs() {
		a.Prefs.MailNotifyMuted = prev
		a.mailNotifyMuted.Store(prev)
		a.Refresh()
		return
	}
	a.mailNotifyMuted.Store(muted)
	a.Refresh()
}

// confirmOverwriteCorruptPrefs backs up a corrupt preferences.json and then writes
// the current in-memory preferences. Ordinary Save remains blocked while read-only.
func (a *App) confirmOverwriteCorruptPrefs() error {
	path, _, _ := prefs.Paths(a.Data)
	if !a.PrefsReadOnly && !prefs.IsCorrupt(path) {
		return prefs.ErrPrefs("当前偏好文件未处于损坏只读保护")
	}
	if _, err := prefs.SaveConfirmedOverwrite(path, &a.Prefs); err != nil {
		a.RecordRuntimeError(diagnostics.CategoryPrefs, "PREFS_CONFIRMED_OVERWRITE_FAILED", err.Error(), "confirmOverwriteCorruptPrefs")
		a.SyncPrefsDiagnostics()
		return err
	}
	loaded, _, loadErr := prefs.LoadWithRecovery(path)
	if loadErr != nil {
		a.PrefsLoadErr = loadErr
		a.PrefsReadOnly = prefs.IsCorrupt(path)
		a.RecordRuntimeError(diagnostics.CategoryPrefs, "PREFS_OVERWRITE_RELOAD_FAILED", loadErr.Error(), "confirmOverwriteCorruptPrefs")
		a.SyncPrefsDiagnostics()
		return loadErr
	}
	a.Prefs = loaded
	a.PrefsReadOnly = false
	a.PrefsLoadErr = nil
	a.layoutLoaded = false
	a.islandDraft.loaded = false
	a.startupSettingsLoaded = false
	a.SyncPrefsDiagnostics()
	return nil
}

// reloadProtectedPrefs 从磁盘重新加载偏好配置：当用户在外部修复了损坏配置或解除只读锁后，
// 成功加载会清除只读标记与加载错误，并让本地缓存存储下次访问时重新读取。
func (a *App) reloadProtectedPrefs() error {
	path, _, _ := prefs.Paths(a.Data)
	loaded, _, err := prefs.LoadWithRecovery(path)
	if err != nil {
		a.PrefsLoadErr = err
		a.PrefsReadOnly = prefs.IsCorrupt(path)
		a.RecordRuntimeError(diagnostics.CategoryPrefs, "PREFS_RELOAD_FAILED", err.Error(), "reloadProtectedPrefs")
		a.SyncPrefsDiagnostics()
		return err
	}
	a.Prefs = loaded
	a.PrefsReadOnly = false
	a.PrefsLoadErr = nil
	a.layoutLoaded = false
	a.islandDraft.loaded = false
	a.startupSettingsLoaded = false
	a.SyncPrefsDiagnostics()
	return nil
}

// mirrorSettingToPreferences mirrors a C++-acknowledged setting change into
// in-memory Preferences and preferences.json without touching settings.json.
func (a *App) mirrorSettingToPreferences(key string, value any) {
	a.mirrorSettingToPreferencesWithOptions(key, value, false)
}

func (a *App) mirrorSettingToPreferencesWithOptions(key string, value any, syncReducedMotion bool) {
	synced, shared := prefs.MirrorAcknowledgedSettingWithOptions(key, value, syncReducedMotion, a.Prefs)
	if !shared {
		return
	}
	a.Prefs = synced
	if a.Data == "" || a.PrefsReadOnly {
		return
	}
	prefsPath, _, _ := prefs.Paths(a.Data)
	if err := prefs.SavePreferenceMirror(prefsPath, &synced); err != nil {
		a.RecordRuntimeError(diagnostics.CategoryPrefs, "PREFS_MIRROR_SAVE_FAILED", err.Error(), "pushNative")
	}
	a.SyncPrefsDiagnostics()
}

// pushNative sends one update command to the island.
// Single-writer contract:
//   - Online (a.Connected): C++ LyricIsland.exe is the sole writer of settings.json.
//     Go only sends IPC "update" and mirrors shared fields to preferences.json
//     after receiving a success reply.
//   - Offline (!a.Connected): Go may atomically persist settings.json only when it
//     is not corrupt; State C errors are never masked by CoreDefaultsMap().
func (a *App) pushNative(key string, value any) {
	a.recordBreadcrumb("ipc", "update:"+key, fmt.Sprintf("connected=%v", a.Connected), true)
	a.clearDisabledModuleForNativeKey(key, value)
	payload := map[string]any{"key": key, "value": value}
	if key == "Animation" {
		// The center presents one toggle for both native motion flags.
		payload["syncReducedMotion"] = true
	}
	if a.Connected {
		if a.onCommand != nil {
			a.onCommand("update", payload)
			return
		}
		if a.Win == nil && a.onAsyncRequest == nil {
			return
		}
		a.startAsync(func() {
			reply, err := a.requestIslandAsync("update", payload)
			a.applyAsync(func() {
				if a.applyCommandReply("update", reply, err) {
					mygo.App.Quit()
					return
				}
				if err == nil && reply != nil && reply["success"] == true {
					a.mirrorSettingToPreferencesWithOptions(key, value, key == "Animation")
				}
			})
		}, func(any) {
			a.resetCommandState("update")
			a.pushToast("执行命令时发生内部异常，请重试。")
		})
		return
	}

	if a.Data != "" {
		settingsPath := filepath.Join(a.Data, "settings.json")
		if err := prefs.CheckWritable(settingsPath); err != nil {
			a.RecordRuntimeError(diagnostics.CategoryPrefs, "SETTINGS_READONLY_BLOCKED", err.Error(), "pushNative")
			a.SyncPrefsDiagnostics()
			a.pushToast("设置保存失败：" + err.Error())
			return
		}
		settings, err := prefs.LoadSettingsMap(a.Data)
		if err != nil {
			a.RecordRuntimeError(diagnostics.CategoryPrefs, "SETTINGS_CORRUPT_BLOCKED", err.Error(), "pushNative")
			a.SyncPrefsDiagnostics()
			a.pushToast("设置保存失败：" + err.Error())
			return
		}
		if a.PrefsReadOnly {
			msg := "偏好文件异常，原文件已保留（只读保护）"
			if a.PrefsLoadErr != nil {
				msg = a.PrefsLoadErr.Error()
			}
			a.RecordRuntimeError(diagnostics.CategoryPrefs, "PREFS_READONLY_BLOCKED", msg, "pushNative")
			a.SyncPrefsDiagnostics()
			a.pushToast("设置保存失败：" + msg)
			return
		}
		settings = prefs.ApplyPartialSettingUpdateWithOptions(settings, key, value, key == "Animation")
		synced := prefs.SyncSettingsToPreferences(settings, a.Prefs)
		if err := prefs.SaveSyncedDualStore(a.Data, synced, settings); err != nil {
			a.RecordRuntimeError(diagnostics.CategoryPrefs, "SETTINGS_SAVE_FAILED", err.Error(), "pushNative")
			a.SyncPrefsDiagnostics()
			a.pushToast("设置保存失败：" + err.Error())
			return
		}
		a.setStateSettings(settings)
		a.Prefs = synced
		a.SyncPrefsDiagnostics()
	}
	if a.onCommand != nil {
		a.onCommand("update", payload)
	}
}

func boolInt(b bool) int {
	if b {
		return 1
	}
	return 0
}

// View builds the reactive control center view tree in MyGo v1.0.
func (a *App) View() {
	a.ensureScrollsInit()
	a.bindClickGuard()
	st := a.signals()
	ui.Dynamic(func() {
		_ = st.rev.Get()
		_ = ui.Current().Size().Get()
		if a.isCenterHidden() {
			a.dirtyWhileHidden = true
			ui.Box()
			return
		}
		prevApp := currentBuildApp
		currentBuildApp = a
		st.beginBuildFrame()
		st.building = true
		defer func() {
			st.building = false
			currentBuildApp = prevApp
		}()
		a.viewBody()
	})
}

func (a *App) viewBody() {
	stage := a.Page == PageIsland60 && a.islandBaseTab == islandMotionStage60 && strings.TrimSpace(a.topSearchQuery20) == ""
	if (!stage && (a.musicStage.native.active || a.musicStage.native.cancel != nil)) || (a.musicStage.native.active && !a.Connected) {
		a.musicStage.native.reset()
		a.musicStage.start = time.Time{}
	}
	if (a.Page != PageIsland60 || stage) && (a.nativeIslandPreview60.pending || a.nativeIslandPreview60.cancel != nil || a.nativeIslandPreview60.frame != nil) {
		a.nativeIslandPreview60.reset()
	}
	a.Shell60 = true
	a.view60()
}
