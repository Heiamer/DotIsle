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

func TestExtensionManagementNavigation(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.navigate(PageOverview60)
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
		if _, ok := tt.Find(extension.name); ok {
			t.Fatalf("disabled extension is visible in the sidebar: %s", extension.id)
		}
		a.navigate(extension.page)
		if a.Page != PageOverview60 {
			t.Fatalf("disabled extension can be opened: %s", extension.id)
		}
	}
	packet["pendingPage"] = "hydration"
	a.ApplyPacket(packet, true, "")
	if a.Page != PageOverview60 {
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
	tt.Frame()
	for _, label := range []string{"概览", "灵动岛", "功能中心", "通用设置"} {
		if _, ok := tt.AccessByRole(ui.RoleButton, label); !ok {
			t.Fatalf("missing fixed navigation button %q", label)
		}
	}
	clickHubAction(t, tt, "筛选 健康与生态", "启用喝水提醒")
	if a.Page != PageModules60 || a.extensionEnabled(PageHydration60) || command != "extensionSetEnabled" || payload["id"] != "hydration" || payload["enabled"] != true {
		t.Fatalf("disabled hydration must request enablement and wait for confirmation: page=%d command=%s %v", a.Page, command, payload)
	}
	reminders := packet["reminderPlugins"].(map[string]any)
	reminders["hydration"] = map[string]any{"enabled": true}
	a.ApplyPacket(packet, true, "")
	tt.Frame()
	clickUniqueHubButton(t, tt, "配置喝水提醒")
	if a.Page != PageHydration60 {
		t.Fatal("enabled hydration page did not open")
	}
	a.openSettings(tabExtensions)
	reminders["hydration"] = map[string]any{"enabled": false}
	a.ApplyPacket(packet, true, "")
	a.closeSettings()
	if a.Page != PageOverview60 {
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
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	openWidgetCard := func() {
		t.Helper()
		clickHubAction(t, tt, "筛选 效率与桌面", "配置桌面小组件")
	}
	openWidgetCard()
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
	if a.Page != PageOverview60 || a.widgetEditor != nil || a.overviewEditor != nil ||
		a.widgetExamples != nil || a.widgetLibrary != nil || a.widgetSizes != nil {
		t.Fatal("disabling must discard widget editors and previews and leave the widget page")
	}
	if len(a.paletteMatches()) != 0 || len(a.searchSettings("小组件系统", nil)) != 0 {
		t.Fatal("a disabled widget system is still discoverable in search")
	}
	tt.Frame()
	if _, ok := tt.Find("桌面组件"); ok {
		t.Fatal("disabled widgets remain in the main sidebar")
	}
	var command string
	var payload map[string]any
	a.onCommand = func(name string, value any) {
		command, payload = name, value.(map[string]any)
	}
	clickHubAction(t, tt, "筛选 效率与桌面", "启用桌面小组件")
	if a.Page != PageModules60 || a.extensionEnabled(PageWidgets) || command != "extensionSetEnabled" || payload["id"] != "widgets" || payload["enabled"] != true {
		t.Fatalf("disabled widgets must request enablement and wait for confirmation: page=%d command=%s %v", a.Page, command, payload)
	}
	settings["WidgetSystemEnabled"] = true
	a.ApplyPacket(packet, true, "")
	tt.Frame()
	openWidgetCard()
	if a.Page != PageWidgets || len(a.paletteMatches()) == 0 || len(a.searchSettings("小组件系统", nil)) != 1 {
		t.Fatal("widget page and searches must return after enabling")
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

func TestQuotaExtensionDisableCancelsLoginContext(t *testing.T) {
	a := newTestApp(t)
	ctx, cancel := context.WithCancel(context.Background())
	a.quotaSources = quotaSourcePanel{
		open:   true,
		busy:   true,
		cancel: cancel,
		status: "等待官网授权…",
	}
	a.quotaSearch60 = "claude"
	packet := map[string]any{
		"aiQuota": map[string]any{
			"settings": map[string]any{"enabled": false},
		},
	}
	a.ApplyPacket(packet, true, "")
	if ctx.Err() == nil {
		t.Fatal("disabling AI quota extension did not cancel active login context")
	}
	if a.quotaSources.cancel != nil || a.quotaSources.open || a.quotaSources.busy || a.quotaSearch60 != "" {
		t.Fatalf("quotaSources not reset on disable: %+v search=%q", a.quotaSources, a.quotaSearch60)
	}
}
