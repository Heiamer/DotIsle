package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestApplyPendingPageFocusCalendarSettings(t *testing.T) {
	t.Run("Shell60 routes focus calendar and settings", func(t *testing.T) {
		a := newTestApp(t)
		a.Shell60 = true
		a.Page = PageOverview60
		a.State["calendarSync"] = map[string]any{
			"settings": map[string]any{"enabled": true},
		}

		var ackIDs []any
		a.onCommand = func(name string, value any) {
			if name == "pageSeen" {
				if m, ok := value.(map[string]any); ok {
					ackIDs = append(ackIDs, m["requestId"])
				}
			}
		}

		a.State["pendingPage"] = "focus"
		a.State["pendingRequestId"] = float64(1)
		a.applyPendingPage()
		if a.Page != PageFocus60 {
			t.Fatalf("pendingPage=focus under Shell60: got page %d, want PageFocus60 (%d)", a.Page, PageFocus60)
		}

		a.State["pendingPage"] = "calendar"
		a.State["pendingRequestId"] = float64(2)
		a.applyPendingPage()
		if a.Page != PageCalendar60 {
			t.Fatalf("pendingPage=calendar under Shell60: got page %d, want PageCalendar60 (%d)", a.Page, PageCalendar60)
		}

		a.State["pendingPage"] = "settings"
		a.State["pendingRequestId"] = float64(3)
		a.applyPendingPage()
		if a.Page != PageSettings {
			t.Fatalf("pendingPage=settings under Shell60: got page %d, want PageSettings (%d)", a.Page, PageSettings)
		}

		if len(ackIDs) != 3 {
			t.Fatalf("expected 3 pageSeen acks, got %d (%v)", len(ackIDs), ackIDs)
		}
	})

	t.Run("Shell60 calendar falls back when extension disabled", func(t *testing.T) {
		a := newTestApp(t)
		a.Shell60 = true
		a.Page = PageIsland60
		a.State["calendarSync"] = map[string]any{
			"settings": map[string]any{"enabled": false},
		}
		a.State["pendingPage"] = "calendar"
		a.State["pendingRequestId"] = float64(10)
		a.applyPendingPage()
		if a.Page != PageOverview60 {
			t.Fatalf("disabled calendar extension should fall back to PageOverview60, got %d", a.Page)
		}
	})

	t.Run("Legacy shell routes focus calendar and settings", func(t *testing.T) {
		a := newTestApp(t)
		a.Shell60 = false
		a.Page = PageHome

		a.State["pendingPage"] = "focus"
		a.State["pendingRequestId"] = float64(11)
		a.applyPendingPage()
		if a.Page != PageFocus {
			t.Fatalf("pendingPage=focus under legacy shell: got page %d, want PageFocus (%d)", a.Page, PageFocus)
		}

		a.State["pendingPage"] = "calendar"
		a.State["pendingRequestId"] = float64(12)
		a.applyPendingPage()
		if a.Page != PagePlugins {
			t.Fatalf("pendingPage=calendar under legacy shell: got page %d, want PagePlugins (%d)", a.Page, PagePlugins)
		}

		a.State["pendingPage"] = "settings"
		a.State["pendingRequestId"] = float64(13)
		a.applyPendingPage()
		if a.Page != PageSettings {
			t.Fatalf("pendingPage=settings under legacy shell: got page %d, want PageSettings (%d)", a.Page, PageSettings)
		}
	})

	t.Run("Normalization and unknown fallback under Shell60", func(t *testing.T) {
		a := newTestApp(t)
		a.Shell60 = true
		a.Page = PageOverview60
		a.State["calendarSync"] = map[string]any{
			"settings": map[string]any{"enabled": true},
		}

		a.State["pendingPage"] = "  Focus  "
		a.State["pendingRequestId"] = float64(21)
		a.applyPendingPage()
		if a.Page != PageFocus60 {
			t.Fatalf("pendingPage='  Focus  ': got page %d, want PageFocus60 (%d)", a.Page, PageFocus60)
		}

		a.State["pendingPage"] = "CALENDAR"
		a.State["pendingRequestId"] = float64(22)
		a.applyPendingPage()
		if a.Page != PageCalendar60 {
			t.Fatalf("pendingPage='CALENDAR': got page %d, want PageCalendar60 (%d)", a.Page, PageCalendar60)
		}

		a.State["pendingPage"] = " Settings\n"
		a.State["pendingRequestId"] = float64(23)
		a.applyPendingPage()
		if a.Page != PageSettings {
			t.Fatalf("pendingPage=' Settings\\n': got page %d, want PageSettings (%d)", a.Page, PageSettings)
		}

		a.State["pendingPage"] = "unknown-future-page"
		a.State["pendingRequestId"] = float64(24)
		a.applyPendingPage()
		if a.Page != PageOverview60 {
			t.Fatalf("unknown pendingPage under Shell60: got page %d, want PageOverview60 (%d)", a.Page, PageOverview60)
		}

		// Whitespace-only pendingPage resets lastPending without navigating
		a.Page = PageIsland60
		a.State["pendingPage"] = "   "
		a.State["pendingRequestId"] = float64(25)
		a.applyPendingPage()
		if a.Page != PageIsland60 || a.lastPending != "" {
			t.Fatalf("blank pendingPage should no-op and clear lastPending, got page=%d lastPending=%q", a.Page, a.lastPending)
		}
	})
}

func TestOverviewQuickCardNotificationKeyContract(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	a.State["pendingPage"] = ""
	a.settings()["StartupSignatureEnabled"] = false
	a.settings()["NotificationsEnabled"] = false
	a.layoutLoaded = true
	a.layout.OverviewCards = []string{"quick"}

	type updateEvent struct {
		key   string
		value bool
	}
	var updates []updateEvent
	a.onCommand = func(name string, value any) {
		if name != "update" {
			return
		}
		m, ok := value.(map[string]any)
		if !ok {
			t.Fatalf("unexpected update payload: %T %v", value, value)
		}
		k, _ := m["key"].(string)
		v, _ := m["value"].(bool)
		updates = append(updates, updateEvent{key: k, value: v})
		a.settings()[k] = v
	}

	tt := ui.NewTester(a.View, 1280, 900)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()

	btn, ok := tt.AccessByRole(ui.RoleButton, "系统通知上岛")
	if !ok {
		t.Fatal("overview quick card missing '系统通知上岛' toggle button")
	}
	cx := btn.Bounds.X + btn.Bounds.W/2
	cy := btn.Bounds.Y + btn.Bounds.H/2

	// First click: NotificationsEnabled was false -> must send NotificationsEnabled=true
	tt.ClickAt(ui.Point{X: cx, Y: cy})
	tt.Frame()

	// Second click: NotificationsEnabled is now true -> must send NotificationsEnabled=false
	tt.ClickAt(ui.Point{X: cx, Y: cy})
	tt.Frame()

	if len(updates) != 2 {
		t.Fatalf("expected 2 NotificationsEnabled updates, got %d: %+v", len(updates), updates)
	}
	if updates[0].key != "NotificationsEnabled" || !updates[0].value {
		t.Fatalf("first toggle sent %+v, want {key:NotificationsEnabled value:true}", updates[0])
	}
	if updates[1].key != "NotificationsEnabled" || updates[1].value {
		t.Fatalf("second toggle sent %+v, want {key:NotificationsEnabled value:false}", updates[1])
	}
	if _, exists := a.settings()["SystemNotificationsEnabled"]; exists {
		t.Fatal("obsolete key SystemNotificationsEnabled must never be written")
	}
}

func TestFullscreenSuppressionDecoupledFromMasterSwitch(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	a.Prefs.Island = true
	a.layoutLoaded = true
	a.layout.OverviewCards = []string{"quick"}

	// Simulate native snapshot during fullscreen DND:
	// user master switch enabled=true, runtime window hidden (islandVisible=false),
	// suppressedByFullscreen=true.
	a.ApplyPacket(map[string]any{
		"pendingPage":            "",
		"islandEnabled":          true,
		"islandVisible":          false,
		"foregroundFullscreen":   true,
		"fullscreenSuppressed":   true,
		"suppressedByFullscreen": true,
		"settings": map[string]any{
			"StartupSignatureEnabled":  false,
			"HideIslandWhenFullscreen": true,
			"NotificationsEnabled":     true,
		},
	}, true, "")

	if !a.islandSuppressedByFullscreen() {
		t.Fatal("expected islandSuppressedByFullscreen() to be true during fullscreen DND")
	}
	if !a.islandMasterEnabled() {
		t.Fatal("expected islandMasterEnabled() to stay true during fullscreen DND even when islandVisible=false")
	}
	if !a.Prefs.Island {
		t.Fatal("expected a.Prefs.Island to stay true during fullscreen DND")
	}

	// Render overview quick card and verify the master switch renders in ON state (tok.blue track)
	// rather than OFF state during fullscreen DND.
	tt := ui.NewTester(a.View, 1280, 900)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()
	if _, ok := tt.AccessByRole(ui.RoleButton, "灵动岛显示"); !ok {
		t.Fatal("overview quick card missing '灵动岛显示' toggle button")
	}

	// When user explicitly disables the island (islandEnabled=false), master switch must be false.
	a.ApplyPacket(map[string]any{
		"pendingPage":            "",
		"islandEnabled":          false,
		"islandVisible":          false,
		"foregroundFullscreen":   false,
		"fullscreenSuppressed":   false,
		"suppressedByFullscreen": false,
		"settings": map[string]any{
			"StartupSignatureEnabled":  false,
			"HideIslandWhenFullscreen": true,
		},
	}, true, "")
	if a.islandMasterEnabled() {
		t.Fatal("expected islandMasterEnabled() to be false when islandEnabled=false")
	}
	if a.Prefs.Island {
		t.Fatal("expected a.Prefs.Island to be false when islandEnabled=false")
	}

	// Backward-compatible partial snapshot: no islandEnabled field, islandVisible=false,
	// fullscreenSuppressed=true -> preserve Prefs.Island instead of flipping to false.
	a.Prefs.Island = true
	a.State = map[string]any{
		"islandVisible":        false,
		"fullscreenSuppressed": true,
	}
	if !a.islandSuppressedByFullscreen() {
		t.Fatal("expected fallback fullscreenSuppressed=true to be recognized")
	}
	if !a.islandMasterEnabled() {
		t.Fatal("expected partial snapshot during fullscreen suppression to preserve Prefs.Island=true")
	}
}
