package ui

import (
	"context"
	"os"
	"path/filepath"
	"slices"
	"testing"

	"dotisle/settings/mailbox"
	"dotisle/settings/prefs"
	"github.com/egoist/mygo/ui"
)

func sidebarContainsAccessText(tt *ui.Tester, name string) bool {
	for _, info := range tt.AccessAll() {
		if info.Name != name || info.Bounds.W <= 0 || info.Bounds.H <= 0 {
			continue
		}
		if info.Bounds.X >= 0 && info.Bounds.X+info.Bounds.W <= couiDesktopSideW+1 {
			return true
		}
	}
	return false
}

func TestExtensionManagementNavigation(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageIsland60
	packet := map[string]any{
		"settings": map[string]any{"MailExtensionEnabled": false, "WidgetSystemEnabled": false},
		"aiQuota":  map[string]any{"settings": map[string]any{"enabled": false}},
		"reminderPlugins": map[string]any{
			"hydration": map[string]any{"enabled": false},
			"sedentary": map[string]any{"enabled": false},
		},
	}
	a.ApplyPacket(packet, true, "")
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	for _, extension := range extensions60 {
		if sidebarContainsAccessText(tt, extension.name) {
			t.Fatalf("disabled extension is visible in the sidebar: %s", extension.id)
		}
		a.navigate(extension.page)
		if a.Page != PageIsland60 {
			t.Fatalf("disabled extension can be opened: %s", extension.id)
		}
	}
	packet["pendingPage"] = "hydration"
	a.ApplyPacket(packet, true, "")
	if a.Page != PageIsland60 {
		t.Fatal("disabled extension opened from an island request")
	}
	delete(packet, "pendingPage")
	a.openSettings(tabExtensions)
	var command string
	var payload map[string]any
	a.onCommand = func(name string, value any) {
		command, payload = name, value.(map[string]any)
	}
	tt.Frame()
	tt.Frame()
	for _, extension := range extensions60 {
		if _, ok := tt.Find(extension.name + " · 已关闭"); !ok {
			t.Fatalf("missing management switch for %s", extension.id)
		}
		if err := tt.Click(extension.name + " · 已关闭"); err != nil {
			t.Fatal(err)
		}
		if command != "extensionSetEnabled" || payload["id"] != extension.id || payload["enabled"] != true {
			t.Fatalf("incorrect management mutation: %s %v", command, payload)
		}
	}
	if out := os.Getenv("DOTISLE_EXTENSION_CAPTURE"); out != "" {
		if err := os.MkdirAll(out, 0755); err != nil {
			t.Fatal(err)
		}
		for _, theme := range []string{"Light", "Dark"} {
			a.settings()["SettingsTheme"] = theme
			tt.Frame()
			if err := saveCapture60(out, "extensions-"+theme, tt.Image(), tt.Texts()); err != nil {
				t.Fatal(err)
			}
		}
	}
	a.closeSettings()
	reminders := packet["reminderPlugins"].(map[string]any)
	reminders["hydration"] = map[string]any{"enabled": true}
	a.ApplyPacket(packet, true, "")
	tt.Frame()
	if err := tt.Click("健康提醒"); err != nil {
		t.Fatal(err)
	}
	if a.Page != PageHydration60 {
		t.Fatal("enabled hydration page did not open")
	}
	a.openSettings(tabExtensions)
	reminders["hydration"] = map[string]any{"enabled": false}
	a.ApplyPacket(packet, true, "")
	a.closeSettings()
	if a.Page != PageIsland60 {
		t.Fatal("closing settings returned to a disabled page")
	}
}

func TestWidgetExtensionDropsViewsAndRestoresRoutes(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	settings := map[string]any{"MailExtensionEnabled": false}
	packet := map[string]any{"settings": settings}
	a.ApplyPacket(packet, true, "")
	a.navigate(PageWidgets)
	if a.Page != PageWidgets {
		t.Fatal("existing settings without the new key must keep widgets enabled")
	}
	a.paletteQuery = "桌面组件"
	if len(a.paletteMatches()) == 0 || len(a.searchSettings("小组件系统", nil)) != 1 {
		t.Fatal("enabled widgets must be discoverable in both searches")
	}
	a.widgetEditor = &widgetEditorState{}
	a.overviewEditor = &overviewEditorState{}
	a.widgetGalleryExamples(a.now60())
	a.widgetLibraryState()
	a.openSettings(tabExtensions)
	settings["WidgetSystemEnabled"] = false
	a.ApplyPacket(packet, true, "")
	a.closeSettings()
	if a.Page != PageIsland60 || a.widgetEditor != nil || a.overviewEditor != nil ||
		a.widgetExamples != nil || a.widgetLibrary != nil || a.widgetSizes != nil {
		t.Fatal("disabling must discard widget editors and previews and leave the widget page")
	}
	if len(a.paletteMatches()) != 0 || len(a.searchSettings("小组件系统", nil)) != 0 {
		t.Fatal("a disabled widget system is still discoverable in search")
	}
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	if sidebarContainsAccessText(tt, "桌面组件") {
		t.Fatal("disabled widgets remain in the main sidebar")
	}
	settings["WidgetSystemEnabled"] = true
	a.ApplyPacket(packet, true, "")
	tt.Frame()
	if err := tt.Click("桌面组件"); err != nil || a.Page != PageWidgets {
		t.Fatalf("widget sidebar did not return after enabling: %v", err)
	}
}

func TestWidgetExtensionFiltersOverviewWithoutChangingSavedLayout(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Page = PageHome
	layout := prefs.DefaultOverview()
	layout.Cards = []string{"widgets", "widget:weather", "todos"}
	path := filepath.Join(a.Data, "center-overview.json")
	if err := prefs.SaveOverview(path, layout); err != nil {
		t.Fatal(err)
	}
	settings := map[string]any{"WidgetSystemEnabled": false, "MailExtensionEnabled": false}
	if err := os.WriteFile(filepath.Join(a.Data, "settings.json"), []byte(`{"WidgetSystemEnabled":false}`), 0600); err != nil {
		t.Fatal(err)
	}
	a.LoadStartupSettings()
	if a.extensionEnabled(PageWidgets) {
		t.Fatal("disabled widgets were visible before the first snapshot")
	}
	a.ApplyPacket(map[string]any{"settings": settings}, true, "")
	tt := ui.NewTester(a.View, 1200, 800)
	tt.Frame()
	if !slices.Equal(a.overview.config.Cards, []string{"todos"}) {
		t.Fatalf("disabled overview retained widget tiles: %v", a.overview.config.Cards)
	}
	if _, ok := tt.Find("概览管理桌面组件"); ok {
		t.Fatal("disabled overview kept the widget shortcut")
	}
	settings["WidgetSystemEnabled"] = true
	a.ApplyPacket(map[string]any{"settings": settings}, true, "")
	tt.Frame()
	if !slices.Equal(a.overview.config.Cards, layout.Cards) {
		t.Fatalf("enabled overview did not restore saved cards: %v", a.overview.config.Cards)
	}
	if _, ok := tt.Find("概览管理桌面组件"); !ok {
		t.Fatal("enabled overview did not restore the widget shortcut")
	}
}

func TestMailExtensionCancelsAndClearsSession(t *testing.T) {
	a := newTestApp(t)
	settings := map[string]any{"MailExtensionEnabled": false, "VerificationCodeEnabled": true}
	packet := map[string]any{"settings": settings}
	a.ApplyPacket(packet, true, "")
	if a.mail.ctx != nil || a.mailOtpEnabled.Load() {
		t.Fatal("disabled mail extension started on the first snapshot")
	}
	settings["MailExtensionEnabled"] = true
	a.ApplyPacket(packet, true, "")
	session := a.mail.ctx
	if session == nil || !a.mailOtpEnabled.Load() {
		t.Fatal("enabling mail did not start a session")
	}
	watcher, cancel := context.WithCancel(session)
	a.mail.accounts = []*mailAccountState{{ctx: watcher, cancel: cancel, messages: []mailbox.Message{{UID: 7}}}}
	a.mailOpen = true
	settings["MailExtensionEnabled"] = false
	a.ApplyPacket(packet, true, "")
	if watcher.Err() == nil || a.mail.ctx != nil || a.mail.accounts != nil || a.mailOpen || a.mailOtpEnabled.Load() {
		t.Fatal("disabled mail extension retained a watcher, cache or dialog")
	}
	settings["MailExtensionEnabled"] = true
	a.ApplyPacket(packet, true, "")
	defer a.StopMail()
	if a.mail.ctx == nil || a.mail.ctx == session {
		t.Fatal("re-enabled mail did not start a fresh session")
	}
}
