package ui

import (
	"runtime"
	"strings"
	"sync"
	"weak"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// v1AppSignals holds the reactive signals attached to an App instance in MyGo v1.0.
// Keeping them in a side table avoids adding unexported fields that might interfere
// with struct literals in tests.
type v1AppSignals struct {
	rev          *ui.Signal[uint64]
	pageSig      *ui.Signal[int]
	springs      map[string]*appSpring
	scrolls      map[string]*ui.ScrollState
	scrollsReady bool
	boolSigs     map[string]*ui.Signal[bool]
	strSigs      map[string]*ui.Signal[string]
	building     bool
	hasTheme     bool
	lastTheme    ui.Theme
	ptrX         float32
	ptrY         float32
	ptrInside    bool
}

// namedBoolSignal 返回按 App 实例持久化的 bool 信号，供 CrychicUI choice.Toggle / button.ThemeToggle 等组件使用。
func (a *App) namedBoolSignal(key string, current bool) *ui.Signal[bool] {
	if a == nil {
		return ui.NewSignal(current)
	}
	st := a.signals()
	if st.boolSigs == nil {
		st.boolSigs = map[string]*ui.Signal[bool]{}
	}
	sig, ok := st.boolSigs[key]
	if !ok || sig == nil {
		sig = ui.NewSignal(current)
		st.boolSigs[key] = sig
		return sig
	}
	if sig.Peek() != current {
		sig.Set(current)
	}
	return sig
}

// namedStringSignal 返回按 App 实例持久化的 string 信号，供 CrychicUI input.SearchInput 等组件使用。
func (a *App) namedStringSignal(key string, current string) *ui.Signal[string] {
	if a == nil {
		return ui.NewSignal(current)
	}
	st := a.signals()
	if st.strSigs == nil {
		st.strSigs = map[string]*ui.Signal[string]{}
	}
	sig, ok := st.strSigs[key]
	if !ok || sig == nil {
		sig = ui.NewSignal(current)
		st.strSigs[key] = sig
		return sig
	}
	if sig.Peek() != current {
		sig.Set(current)
	}
	return sig
}

// clearNamedStringSignal 移除指定键的持久字符串信号，防止弹窗关闭或切换编辑目标时串值或侧表无限增长。
func (a *App) clearNamedStringSignal(key string) {
	if a == nil || key == "" {
		return
	}
	st := a.signals()
	if st.strSigs != nil {
		delete(st.strSigs, key)
	}
}

// clearNamedStringSignalsWithPrefix 清理指定前缀对应的全部临时持久字符串信号。
func (a *App) clearNamedStringSignalsWithPrefix(prefix string) {
	if a == nil || prefix == "" {
		return
	}
	st := a.signals()
	if st.strSigs == nil {
		return
	}
	for k := range st.strSigs {
		if strings.HasPrefix(k, prefix) {
			delete(st.strSigs, k)
		}
	}
}

// persistentStringSignal 绑定 App 级持久字符串信号与目标字符串指针：
// - 外部修改 *target 后在建树时仅当值变化才同步写回信号；
// - 用户输入修改信号时仅当值真实变化才写回 *target，并按需触发非构建期的 a.Refresh()，避免递归重建与失焦。
func (a *App) persistentStringSignal(key string, target *string, refreshOnChange bool) *ui.Signal[string] {
	current := ""
	if target != nil {
		current = *target
	}
	sig := a.namedStringSignal(key, current)
	ui.Effect(func() {
		v := sig.Get()
		if target == nil || v == *target {
			return
		}
		*target = v
		if refreshOnChange && a != nil && !a.signals().building {
			a.Refresh()
		}
	})
	return sig
}

// persistentTextInput 构造绑定持久字符串信号与稳定 Key 的单行文本输入框，根治动态子树重建失焦。
func (a *App) persistentTextInput(key string, target *string, refreshOnChange bool, placeholder, label string, attrs ...s.Attr) {
	sig := a.persistentStringSignal(key, target, refreshOnChange)
	input := ui.TextInputBase(sig).Key(key).Placeholder(placeholder).Style(attrs...)
	if label != "" {
		input.Label(label)
	}
	input.FocusRing(false)
}

// persistentTextArea 构造绑定持久字符串信号与稳定 Key 的多行文本域，根治弹窗刷新重建失焦。
func (a *App) persistentTextArea(key string, target *string, refreshOnChange bool, maxLength int, attrs ...s.Attr) {
	sig := a.persistentStringSignal(key, target, refreshOnChange)
	area := ui.TextAreaBase(sig)
	if maxLength > 0 {
		area.MaxLength(maxLength)
	}
	area.Key(key).Style(attrs...)
}

// namedScroll 返回按 App 实例持久化的 ScrollState，防止整树刷新时弹窗或侧栏滚动位置自动弹回顶部。
func (a *App) namedScroll(key string) *ui.ScrollState {
	if a == nil {
		return ui.NewScrollState()
	}
	st := a.signals()
	if st.scrolls == nil {
		st.scrolls = map[string]*ui.ScrollState{}
	}
	sc, ok := st.scrolls[key]
	if !ok || sc == nil {
		sc = ui.NewScrollState()
		st.scrolls[key] = sc
	}
	return sc
}

func (a *App) applyTheme(c *ui.Context, th ui.Theme) {
	st := a.signals()
	if st.hasTheme && st.lastTheme == th {
		return
	}
	st.lastTheme = th
	st.hasTheme = true
	c.SetTheme(&th)
}

func baseTheme(dark bool) ui.Theme {
	if dark {
		return *ui.DarkTheme()
	}
	return *ui.LightTheme()
}

var (
	v1SignalsMu     sync.Mutex
	v1Signals       = map[weak.Pointer[App]]*v1AppSignals{}
	currentBuildApp *App
)

// InitScrollStates 显式构造 App 内全部 ScrollState，替代对第三方私有字段的反射探测。
func (a *App) InitScrollStates() {
	if a == nil {
		return
	}
	for i := range a.Scroll {
		a.Scroll[i] = *ui.NewScrollState()
	}
	a.settingsPanel.navScroll = *ui.NewScrollState()
	a.settingsPanel.scroll = *ui.NewScrollState()
	if a.updateNotes != nil && a.updateNotes.scroll == nil {
		a.updateNotes.scroll = ui.NewScrollState()
	}
	a.signals().scrollsReady = true
}

func (a *App) ensureScrollsInit() {
	if a == nil {
		return
	}
	st := a.signals()
	if !st.scrollsReady {
		a.InitScrollStates()
	}
}

func ensureScroll(st *ui.ScrollState) *ui.ScrollState {
	if st == nil {
		return ui.NewScrollState()
	}
	return st
}

// wrapClick binds an onClick handler to the currently building App so state
// mutations made inside legacy callbacks trigger a MyGo v1.0 reactive rebuild.
func wrapClick(fn func()) func() {
	if fn == nil {
		return nil
	}
	app := currentBuildApp
	return func() {
		// MyGo 触发 OnClick 时代表本次鼠标松开已完成点击结算，
		// 立即释放 clickGuard（避免顶层模态层拦截 PointerUp 导致弹窗关闭被锁死 2 秒）
		if app != nil && app.clickGuard != nil && app.clickGuard.release != nil {
			app.clickGuard.release()
		}
		fn()
		if app != nil {
			app.Refresh()
		}
	}
}

func cleanupV1Signals(key weak.Pointer[App]) {
	v1SignalsMu.Lock()
	delete(v1Signals, key)
	v1SignalsMu.Unlock()
}

// releaseSignals explicitly removes the App's reactive signal entry from the
// side table. Entries are also reclaimed automatically when App is garbage
// collected via weak.Pointer + runtime.AddCleanup.
func (a *App) releaseSignals() {
	if a == nil {
		return
	}
	cleanupV1Signals(weak.Make(a))
}

func v1SignalsCount() int {
	v1SignalsMu.Lock()
	defer v1SignalsMu.Unlock()
	return len(v1Signals)
}

func (a *App) signals() *v1AppSignals {
	key := weak.Make(a)
	v1SignalsMu.Lock()
	defer v1SignalsMu.Unlock()
	st := v1Signals[key]
	if st == nil {
		st = &v1AppSignals{
			rev:     ui.NewSignal[uint64](0),
			pageSig: ui.NewSignal(a.Page),
		}
		v1Signals[key] = st
		runtime.AddCleanup(a, cleanupV1Signals, key)
	}
	return st
}

// viewDynamic wraps a sub-view function in MyGo v1.0's ui.Dynamic bound to a's
// reactive revision signal and currentBuildApp so isolated widget tests rebuild
// on Refresh() and wrapClick callbacks.
func (a *App) viewDynamic(fn func()) func() {
	return func() {
		st := a.signals()
		ui.Dynamic(func() {
			_ = st.rev.Get()
			prevApp := currentBuildApp
			currentBuildApp = a
			st.building = true
			defer func() {
				st.building = false
				currentBuildApp = prevApp
			}()
			fn()
		})
	}
}

// requestRebuild bumps the App's reactive revision signal so the retained v1.0
// dynamic view subtree updates immediately on state mutations.
func (a *App) requestRebuild() {
	if a == nil {
		return
	}
	if a.isCenterHidden() {
		a.dirtyWhileHidden = true
		return
	}
	if deckDragging || a.overview.dragging != "" || a.overview.pressed != "" {
		return
	}
	st := a.signals()
	if st.building {
		return
	}
	if g := a.clickGuard; g != nil {
		if st.pageSig.Peek() == a.Page && g.held() {
			g.pending = true
			g.flush.Start()
			return
		}
		g.pending = false
	}
	if st.pageSig.Peek() != a.Page {
		st.pageSig.Set(a.Page)
	}
	st.rev.Set(st.rev.Peek() + 1)
}

// dialogBaseCompat bridges legacy *bool dialog flags to MyGo v1.0's *ui.Signal[bool]
// DialogBase API while keeping the caller's bool pointer synchronized on dismiss.
func dialogBaseCompat(open *bool, onClose func(), fn func(backdrop, panel ui.Element)) {
	if open == nil || !*open {
		return
	}
	sig := ui.NewSignal(*open)
	ui.Effect(func() {
		if !sig.Get() && *open {
			*open = false
			if onClose != nil {
				onClose()
			}
		}
	})
	ui.DialogBase(sig, fn)
}

func borderAttr(col s.Color) s.Attr {
	return s.Of(s.BorderWidth(1), s.BorderColor(col))
}

func shadowAttr(x, y, blur float32, col s.Color) s.Attr {
	return s.Shadow(s.BoxShadow{X: x, Y: y, Blur: blur, Color: col})
}

func insetShadowAttr(x, y, blur float32, col s.Color) s.Attr {
	return s.Shadow(s.BoxShadow{X: x, Y: y, Blur: blur, Color: col, Inset: true})
}

// requestAnimFrame schedules a single next-frame rebuild via MyGo v1.0's ui.OnFrame.
func requestAnimFrame(fn func()) {
	if fn == nil {
		if currentBuildApp == nil {
			return
		}
		fn = currentBuildApp.requestRebuild
	}
	ui.OnFrame(func(ui.Frame) bool {
		fn()
		return false
	})
}

func (a *App) requestAnimFrame() {
	if a == nil {
		return
	}
	requestAnimFrame(a.requestRebuild)
}
