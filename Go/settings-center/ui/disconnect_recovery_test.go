package ui

import (
	"errors"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

func TestShell60SidebarBadgeAndBannerStates(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	a.Connected = false
	a.ConnErr = ""
	a.packetAt = time.Time{}
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	a.Palette.ReducedMotion = true
	tok := theme60(&a.Palette)

	tt := ui.NewTester(a.View, WindowW60, WindowH60)

	// 1. Connecting state before first packet: orange badge, no disconnect banner.
	tt.Frame()
	if st := a.healthStatus60(); st.level != healthConnecting || st.label != "正在连接灵动岛…" || st.semanticColor(&tok) != tok.orange {
		t.Fatalf("unexpected connecting status: %+v", st)
	}
	if _, visible := a.healthBannerVisible60(); visible {
		t.Fatal("disconnect banner should not show before first packet")
	}
	if !tt.HasText("正在连接灵动岛…") {
		t.Fatalf("missing connecting sidebar label: %v", tt.Texts())
	}
	if tt.HasText("重新连接") || tt.HasText("启动灵动岛") {
		t.Fatal("recovery buttons must not show while connecting")
	}

	// 2. Connected state: green badge, no banner.
	a.ApplyPacket(map[string]any{"title": "夜曲", "artist": "周杰伦", "isPlaying": true}, true, "")
	tt.Frame()
	if st := a.healthStatus60(); st.level != healthHealthy || st.label != "灵动岛运行中" || st.semanticColor(&tok) != tok.green {
		t.Fatalf("unexpected connected status: %+v", st)
	}
	if _, visible := a.healthBannerVisible60(); visible {
		t.Fatal("banner should remain hidden when connected")
	}
	if !tt.HasText("灵动岛运行中") {
		t.Fatal("missing connected sidebar label")
	}

	// 3. Disconnected state: red badge, inline banner with ConnErr + recovery buttons, last State preserved.
	const errMsg = "灵动岛未连接，请先启动主程序。"
	a.ApplyPacket(nil, false, errMsg)
	tt.Frame()
	if st := a.healthStatus60(); st.level != healthDisconnected || st.label != "灵动岛未连接" || st.semanticColor(&tok) != tok.red {
		t.Fatalf("unexpected disconnected status: %+v", st)
	}
	if _, visible := a.healthBannerVisible60(); !visible {
		t.Fatal("disconnect banner must be visible when disconnected")
	}
	for _, want := range []string{"灵动岛未连接", errMsg, "重新连接", "启动灵动岛", "夜曲"} {
		if !tt.HasText(want) {
			t.Fatalf("missing expected disconnected text %q in %v", want, tt.Texts())
		}
	}

	// 4. Reconnect packet hides banner automatically.
	a.ApplyPacket(map[string]any{"title": "夜曲", "artist": "周杰伦", "isPlaying": true}, true, "")
	tt.Frame()
	if _, visible := a.healthBannerVisible60(); visible {
		t.Fatal("banner should auto-hide once connected=true")
	}
	if tt.HasText("重新连接") || tt.HasText("启动灵动岛") {
		t.Fatal("recovery buttons should disappear after reconnect")
	}
}

func TestDisconnectBannerRecoveryButtonsAndInFlightGuard(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	a.Palette.ReducedMotion = true

	// Seed a valid snapshot, then drop connection.
	a.ApplyPacket(map[string]any{"title": "夜曲", "artist": "周杰伦"}, true, "")
	a.ApplyPacket(nil, false, "灵动岛未连接，请先启动主程序。")

	launchCalls := 0
	a.onLaunchIsland = func(data string) error {
		launchCalls++
		return errors.New("未找到灵动岛主程序（LyricIsland.exe）")
	}
	wakeCalls := 0
	a.onWakeIsland = func() {
		wakeCalls++
	}
	a.onRequest = func(name string, value any) (map[string]any, error) {
		if name == "state" {
			return map[string]any{"title": "晴天", "artist": "周杰伦"}, nil
		}
		return map[string]any{"success": true}, nil
	}

	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()

	// 1. Clicking 启动灵动岛 surfaces launch failure into a.ConnErr and keeps last valid state.
	if err := tt.Click("启动灵动岛"); err != nil {
		t.Fatalf("click launch button: %v", err)
	}
	tt.Frame()
	if launchCalls != 1 {
		t.Fatalf("launchCalls = %d, want 1", launchCalls)
	}
	if a.Connected {
		t.Fatal("expected app to remain disconnected after launch failure")
	}
	if a.ConnErr != "未找到灵动岛主程序（LyricIsland.exe）" {
		t.Fatalf("unexpected ConnErr after launch failure: %q", a.ConnErr)
	}
	if a.State["title"] != "夜曲" {
		t.Fatalf("expected last valid state preserved, got %v", a.State["title"])
	}
	if !tt.HasText("未找到灵动岛主程序（LyricIsland.exe）") {
		t.Fatalf("banner did not display launch error: %v", tt.Texts())
	}

	// 2. In-flight guard prevents duplicate concurrent clicks.
	a.islandRecovering = true
	a.islandRecoveryAction = "reconnect"
	tt.Frame()
	if !tt.HasText("连接中…") {
		t.Fatalf("expected in-flight reconnect label: %v", tt.Texts())
	}
	a.reconnectIsland()
	a.launchIsland()
	if wakeCalls != 0 || launchCalls != 1 {
		t.Fatalf("in-flight guard failed: wakeCalls=%d launchCalls=%d", wakeCalls, launchCalls)
	}
	a.islandRecovering = false
	a.islandRecoveryAction = ""
	tt.Frame()

	// 3. Clicking 重新连接 wakes pump, probes state, restores connection, and hides banner.
	if err := tt.Click("重新连接"); err != nil {
		t.Fatalf("click reconnect button: %v", err)
	}
	tt.Frame()
	if wakeCalls != 1 {
		t.Fatalf("wakeCalls = %d, want 1", wakeCalls)
	}
	if !a.Connected || a.ConnErr != "" {
		t.Fatalf("expected connected after reconnect, got connected=%v err=%q", a.Connected, a.ConnErr)
	}
	if a.State["title"] != "晴天" {
		t.Fatalf("expected updated snapshot title, got %v", a.State["title"])
	}
	if _, visible := a.healthBannerVisible60(); visible {
		t.Fatal("banner should hide after successful reconnect")
	}
}

func TestIsland60PreviewShowsConnErrWhenDisconnected(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageIsland60
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	a.Palette.ReducedMotion = true
	a.ApplyPacket(nil, false, "无法启动灵动岛（LyricIsland.exe）：拒绝访问")

	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	if tt.HasText("正在连接灵动岛…") {
		t.Fatal("island preview should not show connecting text when disconnected with ConnErr")
	}
	if !tt.HasText("无法启动灵动岛（LyricIsland.exe）：拒绝访问") {
		t.Fatalf("island preview missing ConnErr text: %v", tt.Texts())
	}
}

func TestDisconnectedWeatherAndQuotaControlsAreInert(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	a.Palette.ReducedMotion = true
	a.ApplyPacket(nil, false, "灵动岛未连接，请先启动主程序。")

	tt := ui.NewTester(a.View, 1220, 760)
	tt.Frame()
	if !tt.HasText("需连接灵动岛") {
		t.Fatalf("expected disabled weather hint when disconnected: %v", tt.Texts())
	}
	if r, ok := tt.Find("设置天气城市"); ok {
		tt.ClickAt(r.X+r.W/2, r.Y+r.H/2)
		tt.Frame()
	}
	if a.cityPrompt != nil {
		t.Fatal("disabled weather row should not open city prompt while disconnected")
	}

	// Quota page toggles and threshold buttons should be inert while disconnected.
	a.Page = PageQuota60
	commands := 0
	a.onCommand = func(name string, value any) {
		commands++
	}
	tt.Frame()
	for _, label := range []string{"-", "+"} {
		if r, ok := tt.Find(label); ok {
			tt.ClickAt(r.X+r.W/2, r.Y+r.H/2)
			tt.Frame()
		}
	}
	if commands != 0 {
		t.Fatalf("disabled quota controls sent %d commands", commands)
	}
}
