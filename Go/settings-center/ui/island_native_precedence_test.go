package ui

import (
	"slices"
	"testing"
)

func nativeIslandSettings60(radius float64, size string, hide, devices, verification bool) map[string]any {
	return map[string]any{
		"IslandSizeMode":           size,
		"HideIslandWhenFullscreen": hide,
		"DeviceRemindersEnabled":   devices,
		"VerificationCodeEnabled":  verification,
		"Motion":                   map[string]any{"Radius": radius},
	}
}

func quotaSnapshot60(enabled bool) map[string]any {
	return map[string]any{
		"settings": map[string]any{
			"enabled":       enabled,
			"fiveHour":      float64(20),
			"weekly":        float64(10),
			"relayCurrency": "USD",
		},
	}
}

func TestIslandOrderFollowsReconnectSnapshot(t *testing.T) {
	app := applyTestApp60(t)
	packet := func(first string) map[string]any {
		order := sanitizeModuleOrder60([]string{first})
		slots := make([]any, len(order))
		for index, key := range order {
			slots[index] = key
		}
		return map[string]any{"settings": map[string]any{"IslandModuleOrder": slots}}
	}
	app.ApplyPacket(packet("focus"), true, "")
	if app.readIslandNative60().order[0] != "focus" {
		t.Fatal("reconnect ignored the native order", app.readIslandNative60().order)
	}
	app.ApplyPacket(packet("quota"), true, "")
	if app.readIslandNative60().order[0] != "quota" {
		t.Fatal("fresh snapshot did not update live order", app.readIslandNative60().order)
	}
}

func TestIslandPreviewPausedMusicStillRefreshesSatellite(t *testing.T) {
	app := applyTestApp60(t)
	app.State["activeComponent"] = "music"
	app.State["isPlaying"] = false
	app.State["components"] = []string{"music", "timer:1"}
	app.islandPreview60 = 1
	key, static := app.islandPreviewCache60(nil)
	if static {
		t.Fatal("paused music must not freeze a live satellite")
	}
	app.State["components"] = []string{"music"}
	if next, _ := app.islandPreviewCache60(nil); next == key {
		t.Fatal("removing a timer must invalidate the preview")
	}
	app.islandPreview60 = 0
	if _, static := app.islandPreviewCache60(nil); !static {
		t.Fatal("paused music alone should still reuse the preview")
	}
	for setting, value := range map[string]any{"TransportTheme": "Halo", "LyricProgressColor": "#123456", "ProgressBarStyle": "Thin"} {
		before, _ := app.islandPreviewCache60(nil)
		app.settings()[setting] = value
		if after, _ := app.islandPreviewCache60(nil); before == after {
			t.Fatalf("%s must invalidate paused preview", setting)
		}
	}
}

func TestIslandNativeSnapshotReadsLiveValuesDirectly(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageIsland60
	a.State["settings"] = nativeIslandSettings60(22, "Classic", true, false, false)
	a.State["aiQuota"] = quotaSnapshot60(true)
	native := a.readIslandNative60()
	if native.cornerRadius != 22 || !native.hideFullscreen || native.devices || native.verification || !native.quotaEnabled {
		t.Fatalf("readIslandNative60 did not reflect live snapshot: %+v", native)
	}

	// Nil packet keeps the last good snapshot.
	a.ApplyPacket(nil, false, "pipe closed")
	if a.readIslandNative60().cornerRadius != 22 {
		t.Fatalf("nil packet must keep last native value, got %v", a.readIslandNative60().cornerRadius)
	}

	// Reconnect updates live values immediately.
	reconnect := map[string]any{
		"settings":    nativeIslandSettings60(14, "Classic", false, true, true),
		"aiQuota":     quotaSnapshot60(false),
		"pendingPage": "",
	}
	a.ApplyPacket(reconnect, true, "")
	native = a.readIslandNative60()
	if native.cornerRadius != 14 || native.hideFullscreen || !native.devices || !native.verification || native.quotaEnabled {
		t.Fatalf("reconnect snapshot not reflected: %+v", native)
	}
	if !slices.Equal(native.order, defaultIslandModuleOrder60) {
		t.Fatalf("default order = %v, want %v", native.order, defaultIslandModuleOrder60)
	}
}
