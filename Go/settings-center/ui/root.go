// Native control center shell: adaptive sidebar, titlebar, header and scrolling pages.
package ui

import (
	"fmt"
	"os"
	"reflect"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"dotisle/settings/diagnostics"
	"dotisle/settings/i18n"
	"dotisle/settings/island"
	"dotisle/settings/prefs"
	"github.com/egoist/mygo"
	"github.com/egoist/mygo/ui"
)

// Pages in Page::ALL order (model.rs), routed by the sidebar.
// The first seven entries are the 5.x routes kept for the legacy view path;
// the DotIsle 1.0 routes are appended so both shells can coexist while the
// production control center migrates in vertical slices.
var Pages = []string{"概览", "组件", "计时", "待办", "通知", "设置", "插件"}

// Pages60 are the DotIsle 1.0 routes shown by the persistent sidebar. The page
// constants after PagePlugins index this list through the modern shell only.
var Pages60 = []string{"概览", "灵动岛", "专注与待办", "桌面组件", "系统设置", "AI 额度", "邮箱验证", "喝水提醒", "久坐提醒"}

var pageNavKeys = []string{
	"center.nav.overview", "center.nav.widgets", "center.nav.timers",
	"center.nav.todos", "center.nav.notifications", "center.nav.settings", "center.nav.plugins",
}

var page60NavKeys = []string{
	"center.nav60.overview", "center.nav60.island", "center.nav60.focus_todos",
	"center.nav60.widgets", "center.nav60.settings", "center.nav60.ai_quota",
	"center.nav60.mail", "center.nav60.hydration", "center.nav60.sedentary",
}

func refreshLocalizedNav(_ string) {
	for i, k := range pageNavKeys {
		if i >= len(Pages) {
			break
		}
		if v := i18n.T(k); v != k && v != "" {
			Pages[i] = v
		}
	}
	for i, k := range page60NavKeys {
		if i >= len(Pages60) {
			break
		}
		if v := i18n.T(k); v != k && v != "" {
			Pages60[i] = v
		}
	}
}

func init() {
	refreshLocalizedNav(i18n.Locale())
	i18n.OnChange(refreshLocalizedNav)
}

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
)

// App is the whole control center state; the view reads it, click handlers and
// the island pump mutate it on the main thread through Window.Update.
type App struct {
	mailOtpEnabled atomic.Bool
	mail           mailState
	mailOpen       bool
	quotaFields    quotaFields
	quotaSources   quotaSourcePanel
	Prefs          prefs.Preferences
	InvalidPrefs   bool
	Data           string
	State          map[string]any
	todosRev       uint64
	aiQuotaRev     uint64
	focusCache60   focusTodoCache60
	quotaCache60   quotaViewCache60
	packetAt       time.Time
	Connected      bool
	ConnErr        string
	Page           int
	SettingsTab    uint8
	settingsPanel  settingsPanelState
	IslandTab      uint8
	Scroll         [16]ui.ScrollState
	contentH       [16]float32 // measured page content height, drives the scroll bounds
	Palette        Palette
	Win            *mygo.Window
	ShowCenter     func() // Restores the resident window or recreates it after idle release.
	asyncRequests  atomic.Int32
	overview       overviewState
	layout         prefs.CenterLayout
	layoutLoaded   bool
	navigationOpen bool

	pluginImporting   bool
	extensionPending  map[string]bool
	notificationIcons notificationIconCache
	pendingLang       string
	pendingLangUntil  time.Time

	// DotIsle 1.0 control-center shell (B/C/D/E) state.
	homeView60            int
	focusView60           int
	todoFilter60          int
	focusTaskID60         string
	overviewTodoDraft     string
	todoDraft60           string
	quotaSearch60         string
	quotaTab60            int
	islandPreview60       int
	islandSection60       int
	islandSectionScroll60 [5]ui.ScrollState
	islandSectionH60      [5]float32
	islandUndo60          *islandUndoEntry60
	islandPhysicsExpanded bool
	islandDebounceMu      sync.Mutex
	islandSliderTimers    map[string]*time.Timer
	islandSliderStart     map[string]any
	nativeIslandPreview60 nativeIslandPreview60
	islandModuleDrag60    islandModuleDrag60
	usage60               usageTracker60
	workflowEdit60        workflowEdit60
	layoutEdit60          bool
	layoutDraft60         []string
	calendarMonthOffset60 int

	todoDialog  bool
	sponsorOpen bool
	lastPending string

	// Widgets page: per-kind size choices (model.widget_sizes), default medium.
	widgetSizes         map[string]string
	musicEditor         *musicEditor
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
	openExternal    func(target string) error                            // 可注入的外部链接/目录打开器
	examplesBaseDir string                                               // 可注入的安装根目录（用于定位 Examples）
	frameNow        time.Time
	contentMounted  bool

	// Persistent error history drawer, live health banner, and diagnostics export.
	errorHistory               []diagnostics.ErrorEntry
	errorNextID                int
	errorDrawerOpen            bool
	errorDrawerScroll          ui.ScrollState
	errorExpanded              map[int]bool
	springAdvancedOpen         bool
	healthBannerDismissedKey   string
	lastRecordedConnErr        string
	lastRecordedBackendErr     string
	diagnosticsExporting       bool
	islandRecovering           bool
	islandRecoveryAction       string
	onLaunchIsland             func(data string) error
	onWakeIsland               func()
	DesktopHostHealth          HostHealth
	OnRetryDesktopHost         func()
	lastRecordedDesktopTripped bool

	// Dialog switches owned by the page layer.
	showQuickReminder   bool
	showRuleDialog      bool
	ruleEditID          string
	fontPicker          *fontPickerState
	EnableCityPrompt    bool
	centerVisible       bool
	cityPromptAsked     bool
	cityPrompt          *cityPromptState
	inlineWeather       cityPromptState
	wechatWarning       *wechatWarning
	updateNotes         *updateNotes
	notesCheckedVersion string
	updateReviewLoading bool
	updateDownloading   bool
	quotaRefreshing     bool

	// Command palette (Ctrl+K).
	paletteOpen     bool
	paletteQuery    string
	paletteSelected int

	// Calendar sync inline form, config backup/reset state, and testable file pickers.
	calDraft            *calendarDraftState
	confirmFactoryReset bool
	backupStatusMsg     string
	pickSaveFile        func(title, defaultName string) string
	pickOpenFile        func(title string) string

	// Opening wordmark cover (brand_signature), started when the window shows.
	signatureStart          time.Time
	signaturePending        bool
	openingCanvas           *ui.Canvas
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

// NavigateRoute routes a page token (from CLI --page=<page> or island pendingPage)
// directly to the corresponding MyGo page or settings section.
func (a *App) NavigateRoute(page string) {
	page = strings.TrimSpace(page)
	if page == "" {
		return
	}
	a.navigationOpen = false
	a.cancelOverviewGesture()
	switch strings.ReplaceAll(strings.ToLower(page), "-", "_") {
	case "timers", "focus", "focus_todos", "focusclipboard":
		a.navigate(PageFocus60)
	case "todos":
		a.todoFilter60 = 0
		a.navigate(PageFocus60)
	case "overview", "home":
		a.navigate(PageOverview60)
	case "gesturetutorial":
		a.forceGestureTutorial()
	case "plugins":
		a.navigate(PagePlugins)
	case "extensions":
		a.openSettings(tabExtensions)
	case "quota", "ai_quota", "aiquota":
		a.quotaTab60 = 0
		a.navigate(PageQuota60)
	case "ai_session", "aisession":
		a.quotaTab60 = quotaTabAiSession
		a.navigate(PageQuota60)
	case "mail", "mailverify":
		a.navigate(PageMail60)
	case "hydration", "water", "health", "healthreminders":
		a.navigate(PageHydration60)
	case "sedentary", "stand", "reminders":
		a.navigate(PageSedentary60)
	case "widgets":
		a.navigate(PageWidgets)
	case "notifications", "notificationsdevices":
		a.navigate(PageNotifications)
	case "im", "im_aggregator":
		a.openSettings(2)
	case "calendar", "calendar_sync", "calendarsync":
		a.openSettings(tabCalendarSync)
	case "backup", "config_backup", "configbackup":
		a.openSettings(tabConfigBackup)
	case "multi_monitor", "multimonitor", "fileshelf", "file_shelf", "shelf":
		a.openIslandSection60(islandSectionMultiMonitor)
	case "island":
		a.openIslandSection60(islandSectionOverview)
	case "layout":
		a.openIslandSection60(islandSectionAppearance)
	case "music", "lyrics", "musiclyrics":
		a.openSettings(241)
	case "settings", "system":
		a.navigate(PageSettings)
	case "about", "updates", "update":
		a.openSettings(3)
	default:
		a.navigate(PageOverview60)
	}
}

// applyPendingPage routes the island's pendingPage request, exactly like
// native_sync.rs: timers→Focus, island→Settings tab128, and pageSeen ack.
func (a *App) applyPendingPage() {
	page, _ := a.State["pendingPage"].(string)
	if page == "" {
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
	a.NavigateRoute(page)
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
func (a *App) ApplyPacket(state map[string]any, connected bool, connErr string) {
	if state != nil {
		prev := a.State
		a.State = state
		if prev == nil ||
			stateString(prev, "", "today") != stateString(state, "", "today") ||
			stateString(prev, "", "now") != stateString(state, "", "now") ||
			!reflect.DeepEqual(prev["todos"], state["todos"]) {
			a.todosRev++
		}
		if prev == nil || !reflect.DeepEqual(prev["aiQuota"], state["aiQuota"]) {
			a.aiQuotaRev++
		}
		a.usage60.observe(state, time.Now())
		// native_sync.rs routes pendingPage on every snapshot; without this call the
		// island's "open this page" request (main.rs:1152, published as pendingPage and
		// cleared after the reply) never navigates, so the tray/CLI wake-up was a no-op.
		if enabled, ok := state["islandEnabled"].(bool); ok {
			a.Prefs.Island = enabled
		}
		if lang, ok := a.settings()["Language"].(string); ok && lang != "" {
			norm := i18n.NormalizeLanguageSetting(lang)
			if a.pendingLang != "" {
				if norm == a.pendingLang || time.Now().After(a.pendingLangUntil) {
					a.pendingLang = ""
					a.pendingLangUntil = time.Time{}
				} else {
					norm = ""
				}
			}
			if norm != "" {
				if a.Prefs.Language != norm {
					a.Prefs.Language = norm
					a.savePrefs()
				}
				i18n.SetLanguage(norm)
			}
		}
		a.syncExtensionPages()
		a.applyPendingPage()
		a.syncGesturePractice(state)
	}
	a.Connected = connected
	a.mailOtpEnabled.Store(connected && a.extensionEnabled(PageMail60) && a.settings()["VerificationCodeEnabled"] != false && a.settings()["PauseNotifications"] != true && a.State["sessionLocked"] != true)
	a.syncMailRuntime(connected)
	a.ConnErr = connErr
	a.packetAt = time.Now()
	trimmedConnErr := strings.TrimSpace(connErr)
	if trimmedConnErr == "" {
		a.lastRecordedConnErr = ""
	} else if trimmedConnErr != a.lastRecordedConnErr {
		a.lastRecordedConnErr = trimmedConnErr
		a.recordError("连接", trimmedConnErr)
	}
	trimmedBackendErr := a.backendLastError()
	if trimmedBackendErr == "" {
		a.lastRecordedBackendErr = ""
	} else if trimmedBackendErr != a.lastRecordedBackendErr {
		a.lastRecordedBackendErr = trimmedBackendErr
		a.recordError("核心服务", trimmedBackendErr)
	}
	if a.healthStatus60().level == healthHealthy {
		a.healthBannerDismissedKey = ""
	}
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
	return stateString(a.State, i18n.Tr("此刻，留一点空白"), "title")
}

func (a *App) trackArtist() string {
	return stateString(a.State, i18n.Tr("打开音乐播放器，点屿会自动连接"), "artist")
}

func (a *App) playing() bool {
	return stateBool(a.State, "isPlaying")
}

// Refresh only queues a frame for a visible visit, never for the tray host.
func (a *App) Refresh() {
	if a.Win != nil && (a.centerVisible || a.ShowCenter == nil) {
		a.Win.Invalidate()
	}
}

// applyAsync completes a request on the UI thread even if the window was released.
func (a *App) applyAsync(fn func()) {
	mygo.RunOnMain(func() {
		fn()
		a.Refresh()
	})
}

func (a *App) startAsync(fn func()) {
	a.asyncRequests.Add(1)
	go func() {
		defer a.asyncRequests.Add(-1)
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
	return PageOverview60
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
		if page == PageWidgets && a.widgetLibrary != nil {
			a.widgetLibrary.tabChosen = false
		}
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

func (a *App) openIslandSection60(section int) {
	if section < islandSectionOverview || section > islandSectionMultiMonitor {
		section = islandSectionOverview
	}
	a.navigationOpen, a.paletteOpen = false, false
	a.cancelOverviewGesture()
	if a.Page != PageIsland60 {
		a.dismissPageDialogs60()
	}
	if a.Page == PageSettings {
		a.settingsPanel = settingsPanelState{}
	}
	if a.Page != PageIsland60 || a.islandSection60 != section {
		a.islandSectionScroll60[section] = ui.ScrollState{}
		a.islandSectionH60[section] = 0
	}
	a.Page = PageIsland60
	a.islandSection60 = section
}

// The main window owns a single settings panel. Generic open requests bring
// the existing panel back without losing its route, search or scroll position.
func (a *App) openSettings(tab uint8) {
	if section, ok := islandSectionForTab(tab); ok {
		a.openIslandSection60(section)
		return
	}
	if section, ok := islandSectionForTab(settingLeaf(tab)); ok {
		a.openIslandSection60(section)
		return
	}
	a.navigationOpen, a.paletteOpen = false, false
	a.cancelOverviewGesture()
	if a.Page == PageSettings && tab == TabRoot {
		return
	}
	if a.Page != PageSettings {
		a.dismissPageDialogs60()
	}
	_, section := settingLocation(a.resolveSettingTab(tab))
	tab = section.tab
	if a.Page != PageSettings {
		a.settingsPanel = settingsPanelState{returnPage: a.Page}
	}
	if a.Page != PageSettings || a.SettingsTab != tab {
		a.settingsPanel.scroll, a.settingsPanel.bodyHeight = ui.ScrollState{}, 0
	}
	a.settingsPanel.pendingTarget = ""
	a.settingsPanel.highlightTarget = ""
	a.settingsPanel.highlightUntil = time.Time{}
	if a.settingsPanel.query != "" {
		a.settingsPanel.query, a.settingsPanel.navScroll = "", ui.ScrollState{}
	}
	a.Page, a.SettingsTab = PageSettings, tab
	if tab >= TabIslandFirst && tab <= TabIslandLast {
		a.IslandTab = tab - TabIslandFirst
	}
}

func (a *App) openSettingsTarget(tab uint8, targetID string) {
	a.openSettings(tab)
	if targetID == "" {
		return
	}
	now := a.frameNow
	if now.IsZero() {
		now = time.Now()
	}
	a.settingsPanel.pendingTarget = targetID
	a.settingsPanel.highlightTarget = targetID
	a.settingsPanel.highlightUntil = now.Add(settingHighlightDuration)
}

func (a *App) toggleDark() {
	a.Prefs.Dark = !resolveSettingsDark(&a.Prefs, a.settings(), a.State["settingsDark"])
	a.savePrefs()
	// config.rs validate_setting only accepts "System"/"Light"/"Dark" strings for
	// SettingsTheme; a structured value is rejected and the island keeps the old theme.
	theme := "Light"
	if a.Prefs.Dark {
		theme = "Dark"
	}
	a.pushNative("SettingsTheme", theme)
}

func (a *App) savePrefs() {
	if a.InvalidPrefs {
		a.reportMappedError("偏好设置", "偏好保存", prefs.ErrPrefs("偏好文件异常，原文件已保留，未覆盖写入"))
		return
	}
	path, _, _ := prefs.Paths(a.Data)
	if err := prefs.Save(path, &a.Prefs); err != nil {
		a.reportMappedError("偏好设置", "偏好保存", err)
	}
}

// pushNative sends one update command to the island.
func (a *App) pushNative(key string, value any) {
	a.command("update", map[string]any{"key": key, "value": value})
}

// View builds one frame of the whole window.
func (a *App) View(c *ui.Context) {
	a.view60(c)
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
