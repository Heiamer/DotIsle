package ui

import (
	"dotisle/settings/i18n"
	"math"
	"path/filepath"
	"strings"
	"time"

	"dotisle/settings/prefs"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type overviewState struct {
	config                                                     prefs.Overview
	loaded, edit, manage                                       bool
	widgetsDisabled                                            bool
	catalogScroll                                              *ui.ScrollState
	catalogHeight                                              float32
	catalogMode                                                string
	informationScroll                                          *ui.ScrollState
	pressed, dragging, target                                  string
	pressedAt                                                  time.Time
	startX, startY, pointerX, pointerY                         float32
	resizing                                                   string
	resizeStartX, resizeStartY, resizeInitialW, resizeInitialH float32
	resizeW, resizeH, resizeCanvas, resizeOrigin               float32
}

func (st *overviewState) catalogScrollState() *ui.ScrollState {
	if st.catalogScroll == nil {
		st.catalogScroll = ui.NewScrollState()
	}
	return st.catalogScroll
}

func (st *overviewState) informationScrollState() *ui.ScrollState {
	if st.informationScroll == nil {
		st.informationScroll = ui.NewScrollState()
	}
	return st.informationScroll
}

type overviewRect struct {
	key        string
	x, y, w, h float32
}

func (a *App) loadOverview() {
	disabled := !a.extensionEnabled(PageWidgets)
	if a.overview.loaded && a.overview.widgetsDisabled == disabled {
		return
	}
	a.overview.loaded = true
	a.overview.widgetsDisabled = disabled
	p, err := prefs.LoadOverview(filepath.Join(a.Data, "center-overview.json"))
	if disabled {
		p.Cards = overviewBuiltins(p.Cards)
		p.ScrollPages = overviewBuiltins(p.ScrollPages)
		if len(p.ScrollPages) == 0 {
			p.ScrollPages = []string{"music"}
		}
		p.Information = nil
		for key := range p.Sizes {
			if overviewWidgetKey(key) {
				delete(p.Sizes, key)
			}
		}
	}
	a.overview.config = p
	if err != nil {
		a.pushToast(tr(i18n.KeyUiOverviewF079748c) + err.Error())
	}
}
func (a *App) saveOverview() {
	if !a.extensionEnabled(PageWidgets) {
		return
	}
	if err := prefs.SaveOverview(filepath.Join(a.Data, "center-overview.json"), a.overview.config); err != nil {
		a.pushToast(tr(i18n.KeyUiOverviewCf134a38) + err.Error())
	}
}

func overviewWidgetKey(key string) bool {
	switch key {
	case "widgets", "information", "wireless", "agenda", "cpu", "memory", "week":
		return true
	}
	return strings.HasPrefix(key, "widget:") || strings.HasPrefix(key, "plugin:")
}

func overviewBuiltins(keys []string) []string {
	var visible []string
	for _, key := range keys {
		if !overviewWidgetKey(key) {
			visible = append(visible, key)
		}
	}
	return visible
}
func overviewName(key string) string {
	if strings.HasPrefix(key, "plugin:") {
		return tr(i18n.KeyUiOverviewCa111c6f) + strings.TrimPrefix(key, "plugin:")
	}
	if key == "widget:system" {
		return tr(i18n.KeyUiDashboardSystem0121fd3d)
	}
	if key == "information" {
		return tr(i18n.KeyUiOverviewA66ffee1)
	}
	names := map[string]string{"music": tr(i18n.KeyUiDashboardAfb3c40c), "clock": tr(i18n.KeyUiOverview46379843), "todos": tr(i18n.KeyWidgetTodoTitle), "focus": tr(i18n.KeyWidgetFocusTitle), "quick": tr(i18n.KeyUiDashboardE5fcb6fe), "aiQuota": tr(i18n.KeyWidgetQuotaTitle), "stats": tr(i18n.KeyUiOverviewD2ef4246), "notifications": tr(i18n.KeyUiDashboardExpanded95ee10e5), "widgets": tr(i18n.KeyUiCoui204c54093a), "wireless": tr(i18n.KeyWidgetWirelessBatteryTitle), "agenda": tr(i18n.KeyUiOverview997fc05c), "cpu": tr(i18n.KeyCommonSysCpu), "memory": tr(i18n.KeyCommonSysMemory), "week": tr(i18n.KeyUiOverview3733919b)}
	if name := names[key]; name != "" {
		return name
	}
	kind := strings.TrimPrefix(key, "widget:")
	for _, item := range widgetKindLabels {
		if item.kind == kind {
			return item.label
		}
	}
	return key
}
func overviewLayout(keys []string, x, y, w float32) []overviewRect {
	columns := overviewColumns(w)
	unit := (w - float32(columns-1)*16) / float32(columns)
	col := 0
	rowY := y
	out := []overviewRect{}
	for _, key := range keys {
		span := 4
		if key == "music" || key == "widget:calendar" {
			span = 3
		}
		if key == "clock" || key == "stats" || key == "notifications" || key == "widgets" || key == "widget:system" || key == "widget:screenTime" {
			span = 6
		}
		if columns == 8 {
			span = 4
		}
		if col+span > columns {
			col = 0
			rowY += overviewCardHeight + 16
		}
		out = append(out, overviewRect{key, x + float32(col)*(unit+16), rowY, float32(span)*unit + float32(span-1)*16, overviewCardHeight})
		col += span
	}
	return out
}

func overviewColumns(w float32) int {
	if w < 840 {
		return 8
	}
	return 12
}
func (a *App) moveOverview(from, to string) {
	cards := a.overview.config.Cards
	fi, ti := -1, -1
	for i, key := range cards {
		if key == from {
			fi = i
		}
		if key == to {
			ti = i
		}
	}
	if fi < 0 || ti < 0 || fi == ti {
		return
	}
	card := cards[fi]
	cards = append(cards[:fi], cards[fi+1:]...)
	cards = append(cards, "")
	copy(cards[ti+1:], cards[ti:])
	cards[ti] = card
	a.overview.config.Cards = cards
	a.saveOverview()
}
func (a *App) overviewPage(x, y, w float32) float32 {
	p, s := &a.Palette, &a.Palette.Scheme
	if a.overview.edit {
		ui.Shortcut(0, ui.KeyEscape, func() {
			a.cancelOverviewGesture()
			a.overview.edit = false
			a.requestRebuild()
		})
	}
	widgetsEnabled := a.extensionEnabled(PageWidgets)
	label := tr(i18n.KeyUiOverview052eea5a)
	if a.overview.edit {
		label = tr(i18n.KeyUiOverviewA7f5ddff)
	}
	if widgetsEnabled {
		Button(p, tr(i18n.KeyUiOverviewCf46c47c), x+w-224, y+2, 112, 36, label, "", true, true, func() { a.cancelOverviewGesture(); a.overview.edit = !a.overview.edit })
		Button(p, tr(i18n.KeyUiOverview2b23d48a), x+w-104, y+2, 104, 36, tr(i18n.KeyUiFocusSession60C493338e), "add", true, true, func() { a.openOverviewCatalog("cards") })
	}
	a.overview.resizeOrigin = x
	rects := overviewLayoutSized(a.overview.config.Cards, a.overview.config.Sizes, x, y+56, w)
	bottom := y + 56
	for _, rect := range rects {
		a.renderOverviewCard(rect)
		bottom = max(bottom, rect.y+rect.h)
	}
	if widgetsEnabled {
		for _, rect := range rects {
			a.overviewHandle(rect, rects)
			a.overviewResizeHandle(rect, w)
		}
	}
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if a.overview.dragging != "" {
		for _, rect := range rects {
			if rect.key == a.overview.target {
				// TODO(mygo 1.0): .Left(rect.x) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Top(rect.y) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Width(rect.w) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Height(rect.h) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Position(style.Absolute), style.Left(rect.x), style.Top(rect.y), style.Width(rect.w), style.Height(rect.h)).IgnoreInput(true).
					Draw(func(pc *ui.Painter, r ui.Rect) {
						path := continuousCardPath(ui.Rect{X: r.X + 1, Y: r.Y + 1, W: r.W - 2, H: r.H - 2}, CardRadius-1)
						pc.FillPath(path, AlphaCol(s.Primary, .04))
						pc.StrokePath(path, 1, AlphaCol(s.Primary, .5))
					})
			}
		}
		// TODO(mygo 1.0): .Left(a.overview.pointerX - 90) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(a.overview.pointerY - 64) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ghost := ui.Box().Style(style.Position(style.Absolute), style.Left(a.overview.pointerX-90), style.Top(a.overview.pointerY-64), style.Width(180), style.Height(48)).IgnoreInput(true)
		overlayStyle(&ghost, p)
		ghost.Children(func() {
			Icon("open_with", 16, 15, 18, s.OnSurfaceVariant)
			Label(overviewName(a.overview.dragging), 46, 14, 14, s.OnSurface, true, 120)
		})
	}
	return bottom
}
func (a *App) overviewHandle(r overviewRect, rects []overviewRect) {
	c := ui.Current()
	st := &a.overview
	s := &a.Palette.Scheme
	height := float32(44)
	if st.edit {
		height = r.h
	}
	// TODO(mygo 1.0): .Left(r.x) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Top(r.y) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Width(r.w - 60) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	handle := ui.ButtonBase().Key("move-"+r.key).Style(style.Position(style.Absolute), style.Left(r.x), style.Top(r.y), style.Width(r.w-60), style.Height(height), style.Radius(CardRadius), style.Cursor(style.CursorPointer)).Label(tr(i18n.KeyUiOverview261ae1d9) + overviewName(r.key))
	handle.OnPointer(func(ev ui.PointerEvent) {
		px, py := r.x+ev.X, r.y+ev.Y
		switch ev.Kind {
		case ui.PointerPress:
			if ev.Button != 0 || st.resizing != "" {
				return
			}
			if st.pressed == "" {
				st.pressed = r.key
				st.pressedAt = c.Now()
				st.startX = px
				st.startY = py
				if st.edit {
					st.dragging = r.key
					st.target = r.key
					st.pointerX, st.pointerY = px, py
				} else {
					key := r.key
					c.After(450*time.Millisecond, func() {
						if st.pressed == key && st.dragging == "" {
							st.edit = true
							st.dragging = key
							st.target = key
							st.pointerX, st.pointerY = st.startX, st.startY
						}
					})
				}
			}
		case ui.PointerMove:
			if st.pressed != r.key || st.resizing != "" {
				return
			}
			if st.dragging == "" && (st.edit || c.Now().Sub(st.pressedAt) >= 450*time.Millisecond) {
				if st.edit || math.Hypot(float64(px-st.startX), float64(py-st.startY)) < 8 {
					st.edit = true
					st.dragging = r.key
					st.target = r.key
				}
			}
			if st.dragging == r.key {
				st.pointerX, st.pointerY = px, py
				distance := math.MaxFloat64
				for _, target := range rects {
					dx := float64(px - (target.x + target.w/2))
					dy := float64(py - (target.y + target.h/2))
					if d := dx*dx + dy*dy; d < distance {
						distance = d
						st.target = target.key
					}
				}
			}
		case ui.PointerRelease:
			if st.pressed == r.key {
				if st.dragging == r.key {
					a.moveOverview(r.key, st.target)
				}
				st.pressed, st.dragging, st.target = "", "", ""
				a.requestRebuild()
			}
		case ui.PointerCancel:
			if st.pressed == r.key {
				st.pressed, st.dragging, st.target = "", "", ""
				a.requestRebuild()
			}
		}
	})
	opacity := float32(0)
	if st.edit {
		opacity = 1
	}
	icon := Icon("open_with", r.x+r.w-40, r.y+18, 16, s.OnSurfaceVariant)
	// TODO(mygo 1.0): .Opacity is an attribute now: put s.Opacity(…) in the element's Style, given a signal or a function of the state
	icon.Style(ui.LiveOpacity(opacity)).IgnoreInput(true)
}
func (a *App) overviewClock(r overviewRect) {
	c := ui.Current()
	s := &a.Palette.Scheme
	a.cardHeader(r, tr(i18n.KeyUiOverview46379843))
	now := time.Now()
	// TODO(mygo 1.0): c.After(d) asked for a frame later; c.After(d, fn) runs fn then (returning a cancel func): change state in fn
	if !a.isCenterHidden() {
		c.After(time.Second, a.requestRebuild)
	}
	Label(tr(i18n.KeyUiOverview284b0751), r.x+r.w-76, r.y+20, 10, s.OnSurfaceVariant, false, 56)
	Label(now.Format("15:04"), r.x+20, r.y+51, 50, s.OnSurface, true, r.w-40)
	weekday := []string{tr(i18n.KeyUiDesktopAppleD9636d4a), tr(i18n.KeyUiDesktopAppleDded7a48), tr(i18n.KeyUiDesktopAppleC80c6361), tr(i18n.KeyUiDesktopApple584bd4db), tr(i18n.KeyUiDesktopApple712173f5), tr(i18n.KeyUiDesktopApple9e51ca47), tr(i18n.KeyUiDesktopApple77bef63c)}[now.Weekday()]
	Label(now.Format(tr(i18n.KeyUiOverview9e4fd5c0))+" · "+weekday, r.x+22, r.y+116, 12, s.OnSurfaceVariant, false, r.w-44)
	start := now.AddDate(0, 0, -(int(now.Weekday())+6)%7)
	cell := (r.w - 32) / 7
	for i, name := range []string{tr(i18n.KeyCommonWeekdayShortMon), tr(i18n.KeyCommonWeekdayShortTue), tr(i18n.KeyCommonWeekdayShortWed), tr(i18n.KeyCommonWeekdayShortThu), tr(i18n.KeyCommonWeekdayShortFri), tr(i18n.KeyCommonWeekdayShortSat), tr(i18n.KeyCommonWeekdayShortSun)} {
		date := start.AddDate(0, 0, i)
		xx := r.x + 16 + float32(i)*cell
		fg := s.OnSurface
		if date.Day() == now.Day() {
			// TODO(mygo 1.0): .Left(xx + 3) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(r.y + r.h - 81) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Width(cell - 6) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(mix(s.Container, s.Primary, .1))) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(xx+3), style.Top(r.y+r.h-81), style.Width(cell-6), style.Height(60), style.Radius(14), style.Background(Col(mix(s.Container, s.Primary, .1)))).IgnoreInput(true)
			fg = s.Primary
		}
		CenteredText(name, xx, r.y+r.h-74, cell, 18, 10, s.OnSurfaceVariant, false)
		CenteredText(itoa(date.Day()), xx, r.y+r.h-50, cell, 24, 15, fg, true)
	}
}

func (a *App) overviewExtra(r overviewRect) {
	if r.key == "notifications" && r.w >= 620 && len(a.historyEvents()) == 0 {
		a.overviewEmpty(r, true)
		return
	}
	if r.key == "notifications" && expandedOverview(r) {
		a.expandedNotifications(r)
		return
	}
	p, s := &a.Palette, &a.Palette.Scheme
	x, y, w := r.x, r.y, r.w
	a.cardHeader(r, overviewName(r.key))
	switch r.key {
	case "stats":
		labels := []string{tr(i18n.KeyWidgetTodoTitle), tr(i18n.KeyUiOverviewD6bee523), tr(i18n.KeyUiCoui204c54093a), tr(i18n.KeyUiDashboardExpanded95ee10e5)}
		history, _ := a.State["notificationHistory"].([]any)
		values := []int{a.pendingTodos(), a.runningTimers(), a.widgetCount(), len(history)}
		if !a.extensionEnabled(PageWidgets) {
			labels, values = append(labels[:2], labels[3:]...), append(values[:2], values[3:]...)
		}
		tileW := (w - 52) / 2
		for i, label := range labels {
			xx, yy := x+20+float32(i%2)*(tileW+12), y+54+float32(i/2)*82
			Label(itoa(values[i]), xx, yy+4, 32, s.OnSurface, true, tileW-12)
			Label(label, xx+2, yy+48, 11, s.OnSurfaceVariant, false, tileW-12)
		}
	case "notifications":
		events := a.historyEvents()
		cardBadge(p, itoa(len(events))+tr(i18n.KeyUiOverviewEb8c2d5a), x+w-80, y+14, 60, false)
		if len(events) == 0 {
			Icon("volume_up", x+20, y+64, 30, s.OnSurfaceVariant)
			Label(tr(i18n.KeyUiDashboardExpanded9fd18634), x+66, y+65, 16, s.OnSurface, true, w-86)
			Label(tr(i18n.KeyUiDashboardExpandedCcc17200), x+20, y+115, 12, s.OnSurfaceVariant, false, w-40)
		}
		// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
		for i, event := range events {
			if i == 2 {
				break
			}
			top := y + 54 + float32(i)*63
			textX := x + 20
			if event.Kind == "notice" {
				a.notificationRowIcon(event, textX, top+9, 24, s.OnSurfaceVariant)
				textX += 34
			}
			Label(event.Title, textX, top, 14, s.OnSurface, true, x+w-textX-84)
			Label(event.Clock, x+w-70, top+2, 10, s.OnSurfaceVariant, false, 50)
			Label(event.AppName+"  "+event.Body, textX, top+28, 11, s.OnSurfaceVariant, false, x+w-textX-20)
			if i == 0 {
				// TODO(mygo 1.0): .Left(x + 20) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Top(top + 53) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Width(w - 40) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Background(Col(s.OutlineVariant)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Position(style.Absolute), style.Left(x+20), style.Top(top+53), style.Width(w-40), style.Height(1), style.Background(Col(s.OutlineVariant))).IgnoreInput(true)
			}
		}
		widgetTextAction(p, tr(i18n.KeyUiDashboardExpanded65c3e022), tr(i18n.KeyUiDashboardExpandedB7b87b6b), x+20, y+r.h-44, w-40, func() { a.navigate(PageNotifications) })
	case "widgets":
		cardBadge(p, itoa(a.widgetCount())+" / 16", x+w-80, y+14, 60, false)
		Label(tr(i18n.KeyUiOverview55bab2d3), x+20, y+55, 12, s.OnSurfaceVariant, false, w-40)
		tw := (w - 56) / 3
		for i, item := range []struct{ kind, title, icon string }{{"clock", tr(i18n.KeyUiDesktopAppleCb6d970c), "timer"}, {"music", tr(i18n.KeyUiDashboardAfb3c40c), "music_note"}, {"todos", tr(i18n.KeyCommonTodoTitle), "checklist"}} {
			xx := x + 20 + float32(i)*(tw+8)
			// TODO(mygo 1.0): .Left(xx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(y + 84) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Width(tw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(s.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			tile := ui.ButtonBase().Key("quick-widget-"+item.kind).Style(style.Position(style.Absolute), style.Left(xx), style.Top(y+84), style.Width(tw), style.Height(82), style.Radius(14), style.Background(Col(s.High)), style.Cursor(style.CursorPointer)).Label(tr(i18n.KeyUiFocusTodos6094191ce2) + item.title + tr(i18n.KeyUiCoui204c54093a))
			enabled := a.Connected && a.widgetCount() < 16
			tile.Disabled(!enabled)
			hoverLayer(&tile, Col(s.High), s.OnSurface, enabled)
			if enabled {
				kind := item.kind
				tile.OnClick(func() {
					a.command("widgetAdd", map[string]any{"kind": kind, "size": "medium", "style": "original"})
					a.requestRebuild()
				})
			}
			tile.Children(func() {
				Icon(item.icon, (tw-24)/2, 13, 24, s.OnSurfaceVariant)
				CenteredText(item.title, 4, 47, tw-8, 22, 12, s.OnSurface, true)
			})
		}
		Button(p, tr(i18n.KeyUiOverview117cd3f3), x+20, y+r.h-46, w-40, 32, tr(i18n.KeyUiOverview9784fbb1), "arrow_forward", true, true, func() { a.navigate(PageWidgets) })
	default:
		a.overviewWidget(r)
	}
}

// The catalog is a modal side sheet; it preserves the overview's scroll position.
func (a *App) overviewManager() {
	c := ui.Current()
	if !a.overview.manage {
		return
	}
	p, s := &a.Palette, &a.Palette.Scheme
	// TODO(mygo 1.0): c.Size() returns a ui.Reader[ui.Size] (.Get().Width, .Get().Height) in 1.0: read it with Get in a binding to follow it
	_sz := c.Size().Get()
	w, h := _sz.Width, _sz.Height
	dw := float32(520)
	if w < 1000 {
		dw = 480
	}
	open := a.overview.manage
	// TODO(mygo 1.0): ui.DialogBase takes a signal in 1.0, not a pointer: keep open in a *ui.Signal and pass it
	dialogBaseCompat(&open, func() {
		a.overview.manage = false
		a.requestRebuild()
	}, func(backdrop, panel ui.Element) {
		// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
		backdrop.Style(style.Background(AlphaCol(0, .16)))
		panel.Style(
			style.Position(style.Absolute),
			style.Left(w-dw),
			style.Top(0),
			style.Width(dw),
			style.Height(h),
			style.Radius(0),
			style.Background(Col(s.Surface)),
			style.Shadow(style.BoxShadow{X: -4, Y: 0, Blur: 18, Spread: 0, Color: AlphaCol(0, .08)}),
		).Label(tr(i18n.KeyUiOverview2ba5c157))
		panel.Children(func() {
			// TODO(mygo 1.0): .Background(Col(s.Container)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(dw), style.Height(104), style.Background(Col(s.Container)))
			title, detail := tr(i18n.KeyUiOverviewCc61df71), tr(i18n.KeyUiOverviewFc02b4fc)
			if a.overview.catalogMode == "scroll" {
				title, detail = tr(i18n.KeyUiOverviewEb0c891b), tr(i18n.KeyUiOverviewDdf16f83)
			}
			if a.overview.catalogMode == "information" {
				title, detail = tr(i18n.KeyUiOverview5a6f6d4f), tr(i18n.KeyUiOverview72e190aa)
			}
			Label(title, 24, 23, 20, s.OnSurface, true, dw-90)
			Label(detail, 24, 61, 12, s.OnSurfaceVariant, false, dw-48)
			IconButton(p, tr(i18n.KeyUiOverviewD5bd8aa0), dw-58, 19, 34, 34, "close", false, true, func() {
				open = false
				a.overview.manage = false
			})
			viewH := h - 186
			catalogScroll := a.overview.catalogScrollState()
			catalog := ui.ScrollView().Scrollbars(true).Style(style.Position(style.Absolute), style.Left(0), style.Top(104), style.Width(dw), style.Height(viewH)).
				TrackScroll(catalogScroll).Label(tr(i18n.KeyUiOverview6503183a))
			catalog.Children(func() {
				// TODO(mygo 1.0): .Height(a.overview.catalogHeight) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				body := ui.Box().Style(style.Width(dw), style.Height(a.overview.catalogHeight), style.NoShrink(true))
				body.Children(func() {
					y := float32(22)
					for _, wide := range []bool{true, false} {
						title := tr(i18n.KeyUiOverview41a54995)
						if wide {
							title = tr(i18n.KeyUiOverview18b6725b)
						}
						Label(title, 24, y, 13, s.OnSurfaceVariant, true, dw-48)
						y += 30
						keys := []string{}
						for _, key := range a.catalogIDs() {
							if overviewWide(key) == wide {
								keys = append(keys, key)
							}
						}
						cw := (dw - 60) / 2
						ph := cw * overviewCardHeight / 432
						if !wide {
							ph = cw * overviewCardHeight / 282
						}
						ch := ph + 88
						for i, key := range keys {
							top := y + float32(i/2)*(ch+14)
							a.overviewCatalogItem(key, 24+float32(i%2)*(cw+12), top, cw, ph)
						}
						y += float32((len(keys)+1)/2)*(ch+14) + 18
					}
					if y != a.overview.catalogHeight {
						a.overview.catalogHeight = y
						body.Style(style.Height(y))
					}
				})
			})
			// TODO(mygo 1.0): .Top(h - 82) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(s.Container)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(h-82), style.Width(dw), style.Height(82), style.Background(Col(s.Container)))
			Label(tr(i18n.KeyUiOverviewCb9c5ec8)+itoa(len(a.catalogCards()))+tr(i18n.KeyUiOverviewFf408c86), 24, h-69, 12, s.OnSurfaceVariant, false, dw-48)
			Button(p, tr(i18n.KeyUiOverviewAb2bb4d6), 24, h-46, 118, 32, tr(i18n.KeyUiCoui20A191935b), "restart_alt", true, true, a.resetCatalog)
			Button(p, tr(i18n.KeyUiOverviewCada3bab), dw-116, h-57, 92, 36, tr(i18n.KeyUiOverview33246f6a), "", false, true, func() {
				open = false
				a.overview.manage = false
			})
		})
	})
	a.overview.manage = open
}

func overviewWide(key string) bool {
	switch key {
	case "music", "clock", "stats", "notifications", "widgets", "information":
		return true
	}
	return false
}

func (a *App) toggleOverviewCard(key string) {
	keys := append([]string{}, a.catalogCards()...)
	for i, current := range keys {
		if current == key {
			if len(keys) == 1 {
				a.pushToast(tr(i18n.KeyUiOverview953eb454))
				return
			}
			a.setCatalogCards(append(keys[:i], keys[i+1:]...))
			return
		}
	}
	a.setCatalogCards(append(keys, key))
}

func (a *App) overviewCatalogItem(key string, x, y, w, ph float32) {
	s := &a.Palette.Scheme
	selected := false
	for _, current := range a.catalogCards() {
		if current == key {
			selected = true
			break
		}
	}
	// TODO(mygo 1.0): .Background(Col(s.Container)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	item := ui.ButtonBase().Key("catalog-"+key).Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(ph+88), style.Background(Col(s.Container)), style.Radius(16), style.Cursor(style.CursorPointer)).Label(tr(i18n.KeyWidgetShortcutDisplay) + overviewName(key)).Role(ui.RoleCheckBox).Checked(selected)
	if selected {
		// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
		item.Style(style.BorderWidth(1), style.BorderColor(AlphaCol(s.Primary, .55)))
	} else {
		// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
		item.Style(style.BorderWidth(1), style.BorderColor(AlphaCol(s.Outline, .55)))
	}
	hoverLayer(&item, Col(s.Container), s.OnSurface, true)
	item.OnClick(wrapClick(func() {
		a.toggleOverviewCard(key)
	}))
	item.Children(func() {
		preview := ui.Box().Style(style.Position(style.Absolute), style.Left(8), style.Top(8), style.Width(w-16), style.Height(ph-8), style.Radius(12), style.Overflow(style.Clip)).IgnoreInput(true)
		preview.Children(func() {
			baseW := float32(282)
			if overviewWide(key) {
				baseW = 432
			}
			scale := (w - 16) / baseW
			// TODO(mygo 1.0): transforms are attributes in 1.0 (s.X, s.Y, s.Scale, s.Rotate…, or s.Pose(s.Transform{…})), animated with ui.Animate(…); ui.Transforms([]s.Transform{…}) composes them in the order given, as the calls did
			// TODO(mygo 1.0): a transform's origin is an attribute in 1.0 (s.Origin(x, y), fractions of the box, its center when not set)
			ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(baseW), style.Height(overviewCardHeight), style.Origin(0, 0), style.Scale(scale)).Children(func() {
				r := overviewRect{key, 0, 0, baseW, overviewCardHeight}
				a.renderOverviewCard(r)
			})
		})
		Label(overviewName(key), 14, ph+12, 13, s.OnSurface, true, w-52)
		icon, fg := "add", s.OnSurfaceVariant
		if selected {
			icon, fg = "check", s.Primary
		}
		Icon(icon, w-34, ph+13, 16, fg)
		if selected && a.overview.catalogMode != "" && a.overview.catalogMode != "cards" {
			index, total := 0, len(a.catalogCards())
			for i, current := range a.catalogCards() {
				if current == key {
					index = i
					break
				}
			}
			Label(itoa(index+1)+" / "+itoa(total), 14, ph+49, 10, s.OnSurfaceVariant, false, w-100)
			IconButton(&a.Palette, tr(i18n.KeyUiOverviewF5e0c132)+overviewName(key), w-78, ph+42, 28, 28, "arrow_back", false, index > 0, func() { a.moveCatalogCard(key, -1) })
			IconButton(&a.Palette, tr(i18n.KeyUiOverview1ef464f3)+overviewName(key), w-44, ph+42, 28, 28, "arrow_forward", false, index < total-1, func() { a.moveCatalogCard(key, 1) })
		}
	})
}
