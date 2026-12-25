// Native control center shell: adaptive sidebar, titlebar, header and scrolling pages.
package ui

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"runtime/debug"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"dotisle/settings/desktop"
	"dotisle/settings/diagnostics"
	"dotisle/settings/island"
	"dotisle/settings/localapi"
	"dotisle/settings/prefs"
	"github.com/egoist/mygo"
	"github.com/egoist/mygo/ui"
)

// Pages in Page::ALL order (model.rs), routed by the sidebar.
// The first seven entries are the 5.x routes kept for the legacy view path;
// the DotIsle 1.0 routes are appended so both shells can coexist while the
// production control center migrates in vertical slices.
var Pages = []string{"概览", "组件", "计时", "待办", "通知", "设置", "插件"}

// Pages60 为 COUI 17 2.0 控制中心导航轨路由列表。
var Pages60 = []string{"概览", "灵动岛", "专注待办", "桌面组件", "系统设置", "AI 额度", "邮箱验证", "喝水提醒", "久坐提醒", "日历同步"}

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
)

// App is the whole control center state; the view reads it, click handlers and
// the island pump mutate it on the main thread through Window.Update.
type App struct {
	mailOtpEnabled     atomic.Bool
	mailNotifyMuted    atomic.Bool
	mail               mailState
	mailOpen           bool
	calendarForm       calendarFormState
	quotaFields        quotaFields
	quotaSources       quotaSourcePanel
	Prefs              prefs.Preferences
	PrefsReadOnly      bool
	PrefsLoadErr       error
	Data               string
	StartupRecovery    prefs.MigrationRecoveryResult
	StartupRecoveryErr error
	State              map[string]any
	packetAt           time.Time
	Connected          bool
	ConnErr            string
	ConnErrDetail      *diagnostics.ConnErrorInfo
	ConnTracker        *diagnostics.ConnStatusTracker
	ErrorRing          *diagnostics.ErrorRingBuffer
	diagMu             sync.RWMutex
	diagVersion        string
	diagConfigSnap     map[string]any
	diagPrefsSnap      map[string]any
	diagPrefsStatus    diagnostics.PrefsDiagStatus
	Page               int
	SettingsTab        uint8
	settingsPanel      settingsPanelState
	IslandTab          uint8
	Scroll             [20]ui.ScrollState
	contentH           [20]float32 // measured page content height, drives the scroll bounds
	Palette            Palette
	Win                *mygo.Window
	ShowCenter         func() // Restores the resident window or recreates it after idle release.
	asyncRequests      atomic.Int32
	overview           overviewState
	layout             prefs.CenterLayout
	layoutLoaded       bool
	navigationOpen     bool

	pluginImporting   bool
	extensionPending  map[string]bool
	notificationIcons notificationIconCache

	// DotIsle 1.0 control-center shell (B/C/D/E). Shell60 switches the visible
	// navigation, overview, focus/todos, island and quota pages to the new
	// production views; the legacy page path remains for 5.x regression tests.
	Shell60               bool
	homeView60            int
	focusView60           int
	todoFilter60          int
	focusTaskID60         string
	overviewTodoDraft     string
	todoDraft60           string
	quotaSearch60         string
	quotaTab60            int
	islandPreview60       int
	nativeIslandPreview60 nativeIslandPreview60
	islandModuleDrag60    islandModuleDrag60
	islandDraft           islandDraft60
	usage60               usageTracker60
	workflowEdit60        workflowEdit60
	layoutEdit60          bool
	layoutDraft60         []string
	calendarMonthOffset60 int
	guideCollapsed60      bool   // 新手交互速查卡是否折叠（Issue #30 痛点优化）
	topSearchQuery20      string // COUI 17 TopAppBarSearchBar 顶栏联动搜索词

	todoDialog  bool
	editTodoID  string
	lastPending string

	// Focus page extras (workflow editor lives in the Go front-end draft).
	workflowDraftError string

	// Widgets page: per-kind size choices (model.widget_sizes), default medium.
	widgetSizes         map[string]string
	musicEditor         *musicEditor
	progressPreview     progressPreviewState
	gestureTutorial     *gestureTutorial
	tutorialRequired    bool
	curveDraft          *motionCurveDraft
	widgetEditor        *widgetEditorState
	overviewEditor      *overviewEditorState
	widgetExamples      *App
	widgetLibrary       *widgetLibraryState
	localFoldersPending bool
	startupWidgetsOff   bool
	reminderFields      [4]leafEditField

	// Open color picker dialog and the toast message (fresh for a few seconds).
	picker          *pickerState
	toast           string
	toastAt         time.Time
	onCommand       func(name string, value any)                         // 仅用于无窗口单元测试拦截设置变更指令
	onRequest       func(name string, value any) (map[string]any, error) // 单元测试模拟原生应答
	onAsyncRequest  func(name string, value any) (map[string]any, error) // 仅用于单元测试拦截异步 island.Request 调用
	onApplyAsync    func(fn func())                                      // 仅用于无窗口单元测试同步/自定义派发 UI 回调
	onAsyncPanicLog func(summary string)                                 // 可选自定义 panic 日志注入（便于测试隔离与断言）
	frameNow        time.Time
	contentMounted  bool

	// Dialog switches owned by the page layer.
	showQuickReminder   bool
	showRuleDialog      bool
	showSponsorDialog   bool
	ruleEditID          string
	fontPicker          *fontPickerState
	EnableCityPrompt    bool
	centerVisible       bool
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
	lightField              lightFieldState
}

// scrollY is the current page's scroll offset (gallery culling).
func (a *App) scrollY() float32 { return a.Scroll[a.centerPage()].Y }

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
	rawPage, _ := a.State["pendingPage"].(string)
	route := localapi.ResolvePendingPage(rawPage)
	if route.Target == localapi.PendingTargetNone {
		a.lastPending = ""
		return
	}
	// Another portable runtime can share the default pipe. Never follow its page
	// requests; the pump stops a mismatched center, and this keeps one late packet
	// from flashing a window in the meantime.
	if dir, _ := a.State["dataDirectory"].(string); dir != "" && !island.SameDataDir(dir, a.Data) {
		return
	}
	requestKey := route.Normalized
	if requestID, ok := a.State["pendingRequestId"]; ok {
		requestKey = fmt.Sprintf("%s/%v", route.Normalized, requestID)
	}
	if requestKey == a.lastPending {
		return
	}
	a.lastPending = requestKey
	a.navigationOpen = false
	a.cancelOverviewGesture()
	switch route.Target {
	case localapi.PendingTargetFocus:
		if a.Shell60 {
			a.navigate(PageFocus60)
		} else {
			a.navigate(PageFocus)
		}
	case localapi.PendingTargetTodos:
		if a.Shell60 {
			a.todoFilter60 = 0
			a.navigate(PageFocus60)
		} else {
			a.navigate(PageTodos)
		}
	case localapi.PendingTargetOverview:
		if a.Shell60 {
			a.navigate(PageOverview60)
		} else {
			a.navigate(PageHome)
		}
	case localapi.PendingTargetGestureTutorial:
		a.forceGestureTutorial()
	case localapi.PendingTargetPlugins:
		a.navigate(PagePlugins)
	case localapi.PendingTargetExtensions:
		a.openSettings(tabExtensions)
	case localapi.PendingTargetQuota:
		a.navigate(PageQuota60)
	case localapi.PendingTargetMail:
		if a.Shell60 {
			a.navigate(PageMail60)
		} else {
			a.navigate(PagePlugins)
		}
	case localapi.PendingTargetCalendar:
		if a.Shell60 {
			a.navigate(PageCalendar60)
		} else {
			a.navigate(PagePlugins)
		}
	case localapi.PendingTargetHydration:
		if a.Shell60 {
			a.navigate(PageHydration60)
		} else {
			a.navigate(PagePlugins)
		}
	case localapi.PendingTargetSedentary:
		if a.Shell60 {
			a.navigate(PageSedentary60)
		} else {
			a.navigate(PagePlugins)
		}
	case localapi.PendingTargetWidgets:
		a.navigate(PageWidgets)
	case localapi.PendingTargetNotifications:
		a.navigate(PageNotifications)
	case localapi.PendingTargetIsland:
		if a.Shell60 {
			a.navigate(PageIsland60)
		} else {
			a.openSettings(TabIslandFirst)
		}
	case localapi.PendingTargetLayout:
		a.openSettings(TabLayoutEditor)
	case localapi.PendingTargetMusic:
		a.openSettings(241)
	case localapi.PendingTargetAbout:
		a.openSettings(3)
	case localapi.PendingTargetSettings:
		a.openSettings(TabRoot)
	default:
		if a.Shell60 {
			a.navigate(PageOverview60)
		} else {
			a.openSettings(TabRoot)
		}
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
}

// RecordRuntimeError appends a structured error event into the control center's
// bounded error ring buffer for diagnostics queries and bundle exports.
func (a *App) RecordRuntimeError(category diagnostics.ErrorCategory, code, message, ctx string) {
	a.ensureDiagnostics()
	a.ErrorRing.Push(category, code, message, ctx, "settings-center", time.Now())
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
		"controlCenterTheme": a.Prefs.ControlCenterTheme,
		"fontScope":          a.Prefs.FontScope,
	}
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
	add(filepath.Join(os.TempDir(), "dotisle-desktop-host.log"))
	return files
}

func (a *App) nativeDiagnosticsSnapshot() map[string]any {
	reply, err := a.requestIslandAsync("collectLogs", map[string]any{})
	if err != nil || reply == nil {
		return nil
	}
	if diag, ok := reply["diagnostics"].(map[string]any); ok {
		return diag
	}
	return nil
}

// BuildDiagnosticBundle builds a redacted diagnostic bundle safe to serve from
// localapi or export to JSON/ZIP on any goroutine.
func (a *App) BuildDiagnosticBundle() diagnostics.DiagnosticBundle {
	a.ensureDiagnostics()
	a.diagMu.RLock()
	ver := a.diagVersion
	cfgSnap := a.diagConfigSnap
	prefsSnap := a.diagPrefsSnap
	prefsStatus := a.diagPrefsStatus
	a.diagMu.RUnlock()

	return diagnostics.BuildBundle(diagnostics.BundleInput{
		AppVersion:        ver,
		DataDir:           a.Data,
		Now:               time.Now().UTC(),
		ConnStatus:        a.ConnTracker.Snapshot(),
		PrefsStatus:       prefsStatus,
		ConfigSnapshot:    cfgSnap,
		PrefsSnapshot:     prefsSnap,
		NativeDiagnostics: a.nativeDiagnosticsSnapshot(),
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
	a.Connected = connected
	a.mailOtpEnabled.Store(connected && a.extensionEnabled(PageMail60) && a.settings()["VerificationCodeEnabled"] != false && a.settings()["PauseNotifications"] != true && a.State["sessionLocked"] != true)
	a.syncMailRuntime(connected)
	a.ConnErr = connErr
	if connected && connErr == "" {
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
	}
	a.packetAt = now
	a.Refresh()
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

// Refresh only queues a frame for a visible visit, never for the tray host.
func (a *App) Refresh() {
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

func (a *App) pref(key string) any { return a.settings()[key] }

func (a *App) overviewLandingPage() int {
	if a.Shell60 {
		return PageOverview60
	}
	return PageHome
}

// navigate switches the top-level page (Action::Navigate).
func (a *App) navigate(page int) {
	if !a.extensionEnabled(page) {
		page = a.overviewLandingPage()
	}
	if page == PageSettings {
		a.openSettings(TabRoot)
		return
	}
	traceEvent("navigate -> %d", page)
	if page != a.Page {
		a.dismissPageDialogs60()
	}
	a.navigationOpen = false
	a.cancelOverviewGesture()
	if a.Page == PageSettings {
		a.settingsPanel = settingsPanelState{}
	}
	a.Page = page
}

func (a *App) dismissPageDialogs60() {
	if a.cityPrompt != nil && !a.cityPrompt.saving {
		a.cityPrompt = nil
	}
	a.layoutEdit60 = false
	a.islandModuleDrag60 = islandModuleDrag60{}
	if a.workflowEdit60.timer != nil {
		a.closeWorkflow60()
	}
	focusDialog.workflowReturn = fdNone
	fdClose()
}

// The main window owns a single settings panel. Generic open requests bring
// the existing panel back without losing its route, search or scroll position.
func (a *App) openSettings(tab uint8) {
	a.navigationOpen, a.paletteOpen = false, false
	a.cancelOverviewGesture()
	if a.Page == PageSettings && tab == TabRoot {
		return
	}
	if a.Page != PageSettings {
		a.dismissPageDialogs60()
	}
	_, section := settingLocation(settingLeaf(tab))
	tab = section.tab
	if a.Page != PageSettings {
		a.settingsPanel = settingsPanelState{returnPage: a.Page}
	}
	if a.Page != PageSettings || a.SettingsTab != tab {
		a.settingsPanel.scroll, a.settingsPanel.bodyHeight = ui.ScrollState{}, 0
	}
	if a.settingsPanel.query != "" {
		a.settingsPanel.query, a.settingsPanel.navScroll = "", ui.ScrollState{}
	}
	a.Page, a.SettingsTab = PageSettings, tab
	if tab >= TabIslandFirst && tab <= TabIslandLast {
		a.IslandTab = tab - TabIslandFirst
	}
}

func (a *App) toggleDark() {
	before := a.Prefs
	a.Prefs.Dark = !resolveSettingsDark(&a.Prefs, a.settings(), a.State["settingsDark"])
	if !a.savePrefs() {
		a.Prefs = before
		return
	}
	// config.rs validate_setting only accepts "System"/"Light"/"Dark" strings for
	// SettingsTheme; a structured value is rejected and the island keeps the old theme.
	theme := "Light"
	if a.Prefs.Dark {
		theme = "Dark"
	}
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
	settings, err := prefs.LoadSettingsMap(a.Data)
	if err != nil {
		settings = prefs.CoreDefaultsMap()
	}
	settings = prefs.SyncPreferencesToSettings(a.Prefs, settings)
	if err := prefs.SaveSyncedDualStore(a.Data, a.Prefs, settings); err != nil {
		a.RecordRuntimeError(diagnostics.CategoryPrefs, "PREFS_SAVE_FAILED", err.Error(), "savePrefs")
		a.SyncPrefsDiagnostics()
		a.pushToast("偏好保存失败：" + err.Error())
		return false
	}
	a.SyncPrefsDiagnostics()
	return true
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
	a.overview.loaded = false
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
	a.overview.loaded = false
	a.layoutLoaded = false
	a.islandDraft.loaded = false
	a.startupSettingsLoaded = false
	a.SyncPrefsDiagnostics()
	return nil
}

// pushNative sends one update command to the island.
func (a *App) pushNative(key string, value any) {
	settings, err := prefs.LoadSettingsMap(a.Data)
	if err != nil {
		settings = prefs.CoreDefaultsMap()
	}
	settings = prefs.ApplyPartialSettingUpdate(settings, key, value)
	synced := prefs.SyncSettingsToPreferences(settings, a.Prefs)
	_ = prefs.SaveSyncedDualStore(a.Data, synced, settings)
	a.Prefs = synced
	a.command("update", map[string]any{"key": key, "value": value})
}

func boolInt(b bool) int {
	if b {
		return 1
	}
	return 0
}

// View builds one frame of the whole window. A build panic is logged instead of
// tearing the frame down, so integration issues surface in the log file.
func (a *App) View(c *ui.Context) {
	if a.Shell60 {
		a.view60(c)
		return
	}
	defer func() {
		if r := recover(); r != nil {
			logPanic(r)
		}
	}()
	a.releaseLayoutPreview()
	a.loadOverview()
	a.loadCenterLayout()
	if a.Page != PageHome || a.overview.config.View != "cards" || a.overview.manage {
		a.cancelOverviewGesture()
	} else if !a.overview.edit {
		a.finishOverviewResize(false)
	}
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	a.syncBackdropTheme()
	s := &a.Palette.Scheme
	w32, h32 := c.Size()
	w, h := w32, h32

	// The theme drives only MyGo's own defaults; every control below is styled
	// from the palette directly.
	t := *c.Theme()
	t.Dark = a.Palette.Dark
	t.Background = Col(s.Surface)
	c.Root().Background(Col(s.Surface))
	if a.materialActive(c) {
		t.Background = ui.Transparent
		c.Root().Background(ui.Transparent)
	}
	t.Font = UIFont
	t.Surface, t.SurfaceHover, t.SurfacePressed = Col(s.Container), Col(s.High), Col(s.SecondaryContainer)
	t.Text, t.TextMuted = Col(s.OnSurface), Col(s.OnSurfaceVariant)
	t.Accent, t.AccentText = Col(s.Primary), Col(s.OnPrimary)
	t.AccentHover, t.AccentPressed, t.InactiveAccent = Col(mix(s.Primary, s.OnPrimary, .1)), Col(mix(s.Primary, s.OnPrimary, .1)), Col(s.Primary)
	t.Border, t.Focus = ui.Transparent, Col(s.Primary)
	t.Radius, t.Spacing = FieldRadius, 4
	t.DisableAutoDimming = true
	t.FontSize = 14
	c.SetTheme(&t)

	// Frame trace: w/h per build, page markers on navigation (debug aid).
	traceFrame(w, h, a.Page)

	a.frameNow = c.Now()
	root := ui.Box(c).Fill()
	root.Children(func() {
		opaqueOpening := a.prepareOpening(c)
		if !opaqueOpening {
			page := ui.Box(c).Key("page-surface").Absolute().Left(0).Top(0).Width(w).Height(h)
			if a.navigationOpen || a.Page == PageSettings {
				page.IgnoreInput(true).AccessHidden(true).Disabled(true).DimDisabled(false)
			}
			page.Children(func() {
				if !a.materialActive(c) || opticalReduced(c, &a.Palette) {
					ui.Box(c).Fill().Background(Col(s.Surface)).IgnoreInput(true)
				}
				a.paintLightField(c, w, h)
				if a.materialActive(c) && a.leafBool("ControlCenterDynamicColorEnabled", false) {
					ui.Box(c).Absolute().Fill().Background(AlphaCol(s.Surface, .42)).IgnoreInput(true)
				}
				a.paintBackground(c, w, h)
				a.header(c, w, h)
				a.content(c, w, h)
				if a.Page != PageSettings {
					a.paletteView(c, w, h)
					a.overviewManager(c)
				}
			})
		}
		if a.Page != PageSettings {
			a.titlebar(c, w, h)
		}
		if !opaqueOpening {
			a.navigation(c, w, h)
			a.settingsPanelView(c, w, h)
			a.dialogViews(c, w, h)
			a.toastView(c, &a.Palette)
		}
		a.opening(c, w, h)
	})
}

func (a *App) titleGlassButton(c *ui.Context, label string, x, y, w, h float32, iconName string, onClick func()) {
	s := &a.Palette.Scheme
	e := ui.ButtonBase(c).Absolute().Left(x).Top(y).Width(w).Height(h).
		Justify(ui.Center).AlignItems(ui.Center).Label(label).Cursor(ui.CursorPointer)
	if !a.Palette.HighContrast {
		bg := AlphaCol(0xFFFFFF, 0.62)
		border := AlphaCol(0x1E293B, 0.11)
		rim := AlphaCol(0xFFFFFF, 0.96)
		if a.Palette.Dark {
			bg = AlphaCol(0xFFFFFF, 0.07)
			border = AlphaCol(0xFFFFFF, 0.11)
			rim = AlphaCol(0xFFFFFF, 0.14)
		}
		if e.Hovered() {
			if a.Palette.Dark {
				bg = AlphaCol(0xFFFFFF, 0.13)
			} else {
				bg = AlphaCol(0xFFFFFF, 0.84)
			}
		}
		e.Background(bg).Radius(12).Border(1, border).
			BorderConicGradient(opticalFresnelConic(a.Palette.Dark)).
			InsetShadow(0, 1, 0, 0, rim)
		elevationStyle(&e, &a.Palette, elevationControl)
	} else {
		e.Background(Col(s.Container)).Radius(12).Border(1, Col(s.Outline))
	}
	pressMotion(c, &a.Palette, &e, true)
	if onClick != nil && e.Clicked() {
		onClick()
	}
	e.Children(func() {
		ui.Icon(c, Symbol(iconName)).FontSize(18).TextColor(Col(s.OnSurface))
	})
}

// titlebar is the 52px drag strip plus optical glass navigation & caption controls.
func (a *App) titlebar(c *ui.Context, w, h float32) {
	s := &a.Palette.Scheme
	side := a.sidebarWidth(w)
	bar := ui.Box(c).Absolute().Left(side).Top(0).Width(w - side).Height(TitlebarH).DragWindow()
	if opticalReduced(c, &a.Palette) {
		bar.Background(Col(s.Surface))
	}
	a.titleGlassButton(c, "打开导航", 12, 8, 36, 36, "menu", func() { a.ToggleNavigation() })
	themeX := w - 142
	a.titleGlassButton(c, "切换明暗主题", themeX, 8, 34, 34, darkModeIcon(a.Palette.Dark), a.toggleDark)
	a.captionButton(c, w-92, "最小化窗口", "minimize", false, func() {
		if a.Win != nil {
			a.Win.Minimize()
		}
	})
	a.captionButton(c, w-46, "关闭窗口", "close", true, func() {
		if a.Win != nil {
			a.Win.Hide()
		}
	})
}

// captionButton draws one 46×52 window control with glass hover highlight.
func (a *App) captionButton(c *ui.Context, x float32, label, iconName string, close bool, onClick func()) {
	s := &a.Palette.Scheme
	e := ui.ButtonBase(c).Absolute().Left(x).Top(0).Width(46).Height(TitlebarH).
		Justify(ui.Center).AlignItems(ui.Center).Label(label)
	fg := Col(s.OnSurfaceVariant)
	if e.Hovered() {
		if close {
			e.Background(AlphaCol(0xE11D48, 0.88))
			fg = Col(0xFFFFFF)
		} else if a.Palette.Dark {
			e.Background(AlphaCol(0xFFFFFF, 0.09))
			fg = Col(s.OnSurface)
		} else {
			e.Background(AlphaCol(0x111827, 0.05))
			fg = Col(s.OnSurface)
		}
	}
	if onClick != nil && e.Clicked() {
		onClick()
	}
	e.Children(func() {
		ui.Icon(c, Symbol(iconName)).FontSize(18).TextColor(fg)
	})
}

// header is the minimalist architectural page title and floating search bar.
func (a *App) header(c *ui.Context, w, h float32) {
	s := &a.Palette.Scheme
	x := a.sidebarWidth(w) + 32
	page := a.centerPage()
	title, desc := Pages[page], pageDescription(page)
	if page == PageHome {
		title, desc = "概览", "音乐、计时与待办事项"
	}
	Label(c, title, x, TitleY-3, 24, s.OnSurface, true, w-x-220)
	Label(c, desc, x, SubtitleY+2, 13, s.OnSurfaceVariant, false, w-x-210)
	searchX := w - 252
	if page == PageTodos {
		searchX = w - 430
		Button(c, &a.Palette, "新建待办", w-178, TodoActionY, 146, 40, "新建待办", "add", false, true, func() { a.openTodoDialog("") })
	}
	search := ui.ButtonBase(c).Absolute().Left(searchX).Top(TodoActionY).Width(220).Height(40).
		Label("搜索与跳转").Cursor(ui.CursorPointer).Hidden(a.paletteOpen)
	if !a.Palette.HighContrast {
		bg := AlphaCol(0xFFFFFF, 0.62)
		rim := AlphaCol(0xFFFFFF, 0.96)
		if a.Palette.Dark {
			bg = AlphaCol(0xFFFFFF, 0.07)
			rim = AlphaCol(0xFFFFFF, 0.12)
		}
		if search.Hovered() {
			if a.Palette.Dark {
				bg = AlphaCol(0xFFFFFF, 0.11)
			} else {
				bg = AlphaCol(0xFFFFFF, 0.84)
			}
		}
		search.Background(bg).Radius(14).Border(1, AlphaCol(0xFFFFFF, 0.82)).
			BorderConicGradient(opticalFresnelConic(a.Palette.Dark)).
			InsetShadow(0, 1, 0, 0, rim)
		elevationStyle(&search, &a.Palette, elevationControl)
	} else {
		surfaceStyle(&search, &a.Palette, s.Container, FieldRadius)
	}
	if search.Clicked() {
		a.togglePalette()
	}
	search.Children(func() {
		Icon(c, "search", 14, 11, 17, s.OnSurfaceVariant)
		Label(c, "搜索...", 40, 11, 13, s.OnSurfaceVariant, false, 100)
		if !opticalReduced(c, &a.Palette) {
			kbdBg := AlphaCol(0x111827, 0.045)
			kbdBorder := AlphaCol(0x111827, 0.06)
			if a.Palette.Dark {
				kbdBg = AlphaCol(0xFFFFFF, 0.07)
				kbdBorder = AlphaCol(0xFFFFFF, 0.10)
			}
			ui.Box(c).Absolute().Left(154).Top(9).Width(52).Height(22).Radius(7).
				Background(kbdBg).Border(1, kbdBorder).IgnoreInput(true)
			CenteredText(c, "Ctrl K", 154, 9, 52, 22, 11, s.OnSurfaceVariant, false).IgnoreInput(true)
		}
	})
}

func pageDescription(page int) string {
	switch page {
	case PagePlugins:
		return "自由组合积木，扩展灵动岛、概览与桌面。"
	case PageWidgets:
		return "把时间、音乐与小事，轻轻放到桌面。"
	case PageFocus:
		return "选择一段时间，专心完成眼前的事。"
	case PageTodos:
		return "记录安排，按时提醒。"
	case PageNotifications:
		return "收拢每一条提醒，按自己的节奏查看。"
	case PageSettings:
		return "外观、灵动岛与日常偏好，一个地方就好。"
	}
	return ""
}

func darkModeIcon(dark bool) string {
	if dark {
		return "light_mode"
	}
	return "dark_mode"
}

func islandToggleText(p *prefs.Preferences) string {
	if p.Island {
		return "隐藏灵动岛"
	}
	return "显示灵动岛"
}

// content reserves the sidebar and gives every page a bounded scroll viewport.
func (a *App) content(c *ui.Context, w, h float32) {
	frame := desktop.Grid{Width: w, Height: h, Left: a.sidebarWidth(w) + 28, Right: 28, Top: ContentTop, Bottom: 24}.Resolve()
	clipH = float64(frame.Height)
	bodyW := frame.Width
	base := a.centerPage()
	route := fmt.Sprintf("content-%d", base)
	if base == PageHome {
		route += "-" + a.overview.config.View
	}
	body := ui.Box(c).Key(route).Absolute().Left(frame.X).Top(frame.Y).Width(bodyW).Height(frame.Height)
	initial := float32(1)
	if a.contentMounted {
		initial = 0
	}
	progress := appTweenValue(c, body, "entrance", initial, 1, motionPage, a.Palette.ReducedMotion)
	body.Translate(0, 12*(1-progress))
	a.contentMounted = true
	body.Clip()
	body.Children(func() {
		if base == PageHome && a.overview.config.View == "scroll" {
			a.overviewPage(c, 4, 9, bodyW-8)
			return
		}
		scroller := ui.Scroll(c).Scrollbars(false).Fill().TrackScroll(&a.Scroll[base])
		scroller.Children(func() {
			page := ui.Box(c).FillWidth().Height(a.contentH[base])
			page.Children(func() {
				if measured := a.pageBody(c, bodyW+64, base) + 20; measured != a.contentH[base] {
					a.contentH[base] = measured
					c.AnimationFrame()
				}
			})
		})
	})
}

// pageBody measures each page so every action remains reachable in small windows.
func (a *App) pageBody(c *ui.Context, w float32, page int) float32 {
	// Rust: x=36 in window coords (clip at 32), y = content_top + 9 - scroll.
	x, y := float32(4), float32(9)
	switch page {
	case PageHome:
		return a.overviewPage(c, x, y, w-72)
	case PagePlugins:
		return a.pluginsPage(c, x, y, w-72)
	case PageWidgets:
		return a.widgetsPage(c, x, y, w-72)
	case PageFocus:
		return a.focusPage(c, x, y, w-72)
	case PageTodos:
		return a.todosPage(c, x, y, w-72)
	case PageNotifications:
		return a.notificationsPage(c, x, y, w-72)
	}
	return 0
}

// fontWeight picks the semibold face for the selected nav label.
func fontWeight(selected bool) int {
	if selected {
		return 500
	}
	return 400
}

func navIcon(page int) string {
	switch page {
	case PageHome:
		return "home"
	case PageWidgets:
		return "folder"
	case PageFocus:
		return "timer"
	case PageTodos:
		return "checklist"
	case PageNotifications:
		return "volume_up"
	default:
		return "settings"
	}
}
