package ui

import (
	"go/ast"
	"go/parser"
	"go/token"
	"strings"
	"testing"

	"dotisle/settings/i18n"
	"dotisle/settings/prefs"
	"github.com/egoist/mygo/ui"
)

func TestCalendarSyncInputsThemedMaskedAndAccessible(t *testing.T) {
	prevLang := i18n.Language()
	defer i18n.SetLanguage(prevLang)
	i18n.SetLanguage(i18n.LangEnUS)

	for _, tc := range []struct {
		name string
		dark bool
		hc   bool
	}{
		{name: "dark", dark: true, hc: false},
		{name: "high-contrast", dark: false, hc: true},
	} {
		t.Run(tc.name, func(t *testing.T) {
			app := newTestApp(t)
			app.Prefs.Dark = tc.dark
			app.Connected = true
			app.calDraft = &calendarDraftState{
				sourceType:    "CalDav",
				name:          "Work",
				url:           "https://cal.example.com/dav",
				username:      "alice",
				credentialRef: "SuperSecretCred99",
			}
			app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State, tc.hc)

			tt := ui.NewTester(func(c *ui.Context) {
				app.calendarSyncBody(c, &app.Palette, 0, 0, 720)
			}, 720, 1400)
			tt.SetPreferences(ui.Preferences{HighContrast: tc.hc})
			tt.Frame()

			labels := []string{
				i18n.T("center.calendar.name_placeholder"),
				i18n.T("center.calendar.url_placeholder"),
				i18n.T("center.calendar.username_placeholder"),
				i18n.T("center.calendar.cred_placeholder"),
			}
			for _, lbl := range labels {
				if _, ok := tt.Find(lbl); !ok {
					t.Fatalf("%s: expected accessible Calendar Sync input %q", tc.name, lbl)
				}
			}

			// Credential field must be masked with .Password() so plaintext is never rendered.
			for _, visible := range tt.Texts() {
				if strings.Contains(visible, "SuperSecretCred99") {
					t.Fatalf("%s: CalDAV credentialRef leaked in plaintext rendered texts: %q", tc.name, visible)
				}
			}
		})
	}
}

func TestConfigBackupFactoryResetDangerStyleAndUnclippedEnglish(t *testing.T) {
	prevLang := i18n.Language()
	defer i18n.SetLanguage(prevLang)
	i18n.SetLanguage(i18n.LangEnUS)

	app := newTestApp(t)
	app.Connected = true
	app.confirmFactoryReset = true
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)

	tt := ui.NewTester(func(c *ui.Context) {
		app.configBackupBody(c, &app.Palette, 16, 16, 520)
	}, 560, 800)
	tt.Frame()

	confirmLabel := i18n.T("center.backup.reset_confirm")
	btnRect, ok := tt.Find(confirmLabel)
	if !ok {
		t.Fatalf("expected factory reset confirm button %q", confirmLabel)
	}
	if btnRect.W <= 176 {
		t.Fatalf("expected unclipped width > 176px for %q, got %.1f", confirmLabel, btnRect.W)
	}
	// Sample inside left pill edge (away from centered text glyphs) to verify semantic danger red fill.
	px := tt.Image().RGBAAt(int(btnRect.X+10), int(btnRect.Y+btnRect.H/2))
	if int(px.R) <= int(px.B)+40 || int(px.R) <= int(px.G)+40 {
		t.Fatalf("expected semantic danger red background on Confirm Factory Reset, got rgba=%+v", px)
	}
}

func TestRestoredPanelsZeroDiscardedStandaloneKeyCalls(t *testing.T) {
	files := []string{
		"calendar_sync_panel.go",
		"config_backup_panel.go",
		"ai_session_panel.go",
		"multi_monitor_plugins_panel.go",
		"im_aggregator_panel.go",
	}
	fset := token.NewFileSet()
	for _, name := range files {
		file, err := parser.ParseFile(fset, name, nil, 0)
		if err != nil {
			t.Fatalf("parse %s: %v", name, err)
		}
		ast.Inspect(file, func(n ast.Node) bool {
			stmt, ok := n.(*ast.ExprStmt)
			if !ok {
				return true
			}
			call, ok := stmt.X.(*ast.CallExpr)
			if !ok {
				return true
			}
			sel, ok := call.Fun.(*ast.SelectorExpr)
			if !ok {
				return true
			}
			if sel.Sel.Name == "Key" {
				pos := fset.Position(stmt.Pos())
				t.Errorf("standalone discarded c.Key(...) call at %s:%d", name, pos.Line)
			}
			return true
		})
	}
}

func TestRestoredPanelsResponsiveGeometryInvariants(t *testing.T) {
	prevLang := i18n.Language()
	defer i18n.SetLanguage(prevLang)

	viewports := []struct {
		name string
		w, h int
	}{
		{"800x600", 800, 600},
		{"1180x760", WindowW60, WindowH60},
		{"1920x1080", 1920, 1080},
	}
	locales := []string{i18n.LangZhCN, i18n.LangEnUS}
	scales := []float32{1.0, 1.5, 2.0}

	for _, loc := range locales {
		i18n.SetLanguage(loc)
		for _, vp := range viewports {
			for _, sc := range scales {
				app := newTestApp(t)
				app.Connected = true
				app.confirmFactoryReset = true
				app.calDraft = &calendarDraftState{sourceType: "CalDav"}
				app.State["displays"] = []any{
					map[string]any{"id": "mon-1", "label": "Primary 4K Display"},
				}
				app.State["aiSessions"] = map[string]any{
					"sessions": []any{
						map[string]any{
							"id":         "s-1",
							"provider":   "Claude Code",
							"status":     "awaiting_approval",
							"approvalId": "a-1",
							"title":      "Verify Control Center UI",
							"workspace":  `C:\work\DotIsle`,
						},
					},
				}
				app.State["settings"] = map[string]any{
					"CalendarSync": prefs.CalendarSyncSettings{
						Enabled: true,
						Sources: []prefs.CalendarSource{
							{ID: "src-1", Name: "Team Calendar", Type: "CalDav", URL: "https://cal.example.com", Enabled: true},
						},
					}.ToConfigMap(),
				}
				app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)

				panelW := max(float32(360), float32(vp.w)-sidebarW60-56)
				panels := []struct {
					name string
					draw func(c *ui.Context)
				}{
					{"calendar_sync", func(c *ui.Context) { app.calendarSyncBody(c, &app.Palette, 16, 16, panelW) }},
					{"config_backup", func(c *ui.Context) { app.configBackupBody(c, &app.Palette, 16, 16, panelW) }},
					{"ai_session", func(c *ui.Context) { app.aiSessionMonitorBody(c, &app.Palette, 16, 16, panelW) }},
					{"multi_monitor", func(c *ui.Context) { app.multiMonitorBody(c, &app.Palette, 16, 16, panelW) }},
					{"plugin_cards", func(c *ui.Context) { app.lightweightPluginsSection(c, &app.Palette, 16, 16, panelW) }},
					{"im_aggregator", func(c *ui.Context) { app.imAggregatorBody(c, &app.Palette, 16, 16, panelW) }},
				}

				for _, pnl := range panels {
					tt := ui.NewTester(pnl.draw, int(panelW)+32, 2400)
					tt.SetPreferences(ui.Preferences{TextScale: sc})
					tt.Frame()

					var btns []ui.AccessInfo
					for _, info := range tt.AccessAll() {
						if info.Role == ui.RoleButton && info.Bounds.W > 0 && info.Bounds.H > 0 {
							if !isFiniteRect(info.Bounds) {
								t.Fatalf("%s/%s/%s/%.1fx: non-finite button bounds %+v", loc, vp.name, pnl.name, sc, info)
							}
							if info.Bounds.X < 15.5 || info.Bounds.X+info.Bounds.W > 16+panelW+1.0 {
								t.Fatalf("%s/%s/%s/%.1fx: button %q overflows panel [16, %.1f]: %+v",
									loc, vp.name, pnl.name, sc, info.Name, 16+panelW, info.Bounds)
							}
							btns = append(btns, info)
						}
					}
					for i := 0; i < len(btns); i++ {
						for j := i + 1; j < len(btns); j++ {
							if area := rectOverlapArea(btns[i].Bounds, btns[j].Bounds); area > 1.0 {
								t.Fatalf("%s/%s/%s/%.1fx: buttons %q (%+v) and %q (%+v) overlap (area=%.1f)",
									loc, vp.name, pnl.name, sc, btns[i].Name, btns[i].Bounds, btns[j].Name, btns[j].Bounds, area)
							}
						}
					}
				}
			}
		}
	}
}
