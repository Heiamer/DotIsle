package ui

import (
	"path/filepath"
	"slices"
	"testing"

	"dotisle/settings/prefs"
)

func saveIslandDraftFile60(t *testing.T, a *App, saved prefs.IslandEditor) {
	t.Helper()
	if err := prefs.SaveIslandEditor(filepath.Join(a.Data, "island-editor.json"), saved); err != nil {
		t.Fatal(err)
	}
}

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

func recordIslandWrites60(a *App) (map[string]any, *bool) {
	sent := map[string]any{}
	quotaSent := false
	a.onRequest = func(name string, value any) (map[string]any, error) {
		if name == "update" {
			payload := value.(map[string]any)
			sent[payload["key"].(string)] = payload["value"]
		}
		if name == "aiQuotaConfigure" {
			quotaSent = true
		}
		return map[string]any{"success": true}, nil
	}
	return sent, &quotaSent
}

func TestIslandOrderFollowsReconnectWithoutOverwritingPendingDrag(t *testing.T) {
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
	if app.islandDraft.order[0] != "focus" {
		t.Fatal("reconnect ignored the native order", app.islandDraft.order)
	}
	app.moveIslandModule60(0, 2)
	want := slices.Clone(app.islandDraft.order)
	app.ApplyPacket(packet("devices"), true, "")
	sent, _ := recordIslandWrites60(app)
	app.applyIsland60()
	if !slices.Equal(sent["IslandModuleOrder"].([]string), want) {
		t.Fatal("pending drag was overwritten", sent)
	}
	app.ApplyPacket(packet("quota"), true, "")
	if app.islandDraft.order[0] != "quota" {
		t.Fatal("acknowledged order stayed pinned", app.islandDraft.order)
	}
}

func TestIslandApplyAcknowledgesOnlyTheSubmittedModuleValues(t *testing.T) {
	app := applyTestApp60(t)
	app.islandDraft.modules["devices"] = false
	app.onRequest = func(name string, value any) (map[string]any, error) {
		if name == "update" && value.(map[string]any)["key"] == "DeviceRemindersEnabled" {
			app.islandDraft.modules["devices"] = true
			app.islandDraft.dirty = true
		}
		return map[string]any{"success": true}, nil
	}
	app.applyIsland60()
	app.ApplyPacket(map[string]any{"settings": map[string]any{"DeviceRemindersEnabled": false}}, true, "")
	if app.islandDraft.native.devices || !app.islandDraft.modules["devices"] || !app.islandDraft.dirty {
		t.Fatal("acknowledgement erased a later user edit", app.islandDraft)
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

func TestIslandDraft60NativeSnapshotBeatsLocalMirror(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageIsland60
	a.State["settings"] = nativeIslandSettings60(22, "Mini", true, false, false)
	a.State["aiQuota"] = quotaSnapshot60(true)
	saveIslandDraftFile60(t, a, prefs.IslandEditor{
		TopGap:               18,
		ExpandedCornerRadius: 44,
		DualSatellite:        false,
		ModuleOrder:          []string{"focus", "music", "devices", "verification", "quota"},
		ModuleVisibility: map[string]bool{
			"music": false, "devices": true, "verification": true, "focus": false, "quota": false,
		},
	})
	a.ensureIslandDraft60()
	d := a.islandDraft
	if d.cornerRadius != 22 {
		t.Fatalf("cornerRadius = %v, want native 22, not local 44", d.cornerRadius)
	}
	if d.sizeMode != "mini" || !d.hideFullscreen {
		t.Fatalf("native size/hide not loaded: %q %v", d.sizeMode, d.hideFullscreen)
	}
	if d.modules["devices"] || d.modules["verification"] {
		t.Fatalf("local visibility overwrote native device/verification: %#v", d.modules)
	}
	if !d.modules["quota"] {
		t.Fatalf("local quota overwrote authoritative snapshot: %#v", d.modules)
	}
	if d.modules["music"] || d.modules["focus"] {
		t.Fatalf("preview-only visibility must stay local: %#v", d.modules)
	}
	if d.topGap != 18 || d.dualSatellite || d.order[0] != "focus" {
		t.Fatalf("preview-only fields lost local values: %+v", d)
	}
	sent, quotaSent := recordIslandWrites60(a)
	a.applyIsland60()
	if sent["MotionRadius"] != float64(22) {
		t.Fatalf("MotionRadius = %#v, want 22", sent["MotionRadius"])
	}
	if sent["IslandSizeMode"] != "Mini" || sent["HideIslandWhenFullscreen"] != true {
		t.Fatalf("native size/hide not sent from snapshot: %#v", sent)
	}
	if sent["DeviceRemindersEnabled"] != false || sent["VerificationCodeEnabled"] != false {
		t.Fatalf("native device/verification not sent from snapshot: %#v", sent)
	}
	if *quotaSent {
		t.Fatal("unchanged quota row must not be sent")
	}
}

func TestIslandDraft60NoNativeKeysUseLegacyLocalFallback(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageIsland60
	a.State["settings"] = map[string]any{"IslandSizeMode": "Classic"}
	delete(a.State, "aiQuota")
	saveIslandDraftFile60(t, a, prefs.IslandEditor{
		TopGap:               18,
		ExpandedCornerRadius: 30,
		DualSatellite:        false,
		ModuleVisibility: map[string]bool{
			"music": true, "devices": false, "verification": false, "focus": true, "quota": true,
		},
	})
	a.ensureIslandDraft60()
	d := a.islandDraft
	if d.cornerRadius != 30 || d.topGap != 18 || d.dualSatellite {
		t.Fatalf("legacy fallback not loaded: %+v", d)
	}
	if d.modules["devices"] || d.modules["verification"] {
		t.Fatalf("legacy device/verification fallback not loaded: %#v", d.modules)
	}
	if !d.modules["quota"] || d.native.quotaKnown {
		t.Fatalf("quota preview fallback/known = %v/%v", d.modules["quota"], d.native.quotaKnown)
	}
	sent, quotaSent := recordIslandWrites60(a)
	a.applyIsland60()
	if sent["MotionRadius"] != float64(30) {
		t.Fatalf("MotionRadius = %#v, want fallback 30", sent["MotionRadius"])
	}
	if *quotaSent {
		t.Fatal("quota without an authoritative snapshot must not be sent")
	}

	// A true no-snapshot app must not panic or invent native values; it keeps the
	// same legacy local fallback and still refuses to claim a quota write.
	noSnapshot := &App{Prefs: prefs.Default(), Data: a.Data, Connected: false}
	noSnapshot.ensureIslandDraft60()
	if noSnapshot.islandDraft.cornerRadius != 30 || noSnapshot.islandDraft.topGap != 18 {
		t.Fatalf("no-snapshot fallback = %+v", noSnapshot.islandDraft)
	}
	if noSnapshot.islandDraft.modules["devices"] || noSnapshot.islandDraft.native.quotaKnown {
		t.Fatalf("no-snapshot invented native state: %+v", noSnapshot.islandDraft)
	}
}

func TestIslandDraft60SnapshotEditReconnectAndUserIntent(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageIsland60
	a.State["settings"] = nativeIslandSettings60(38, "Classic", false, true, true)
	a.State["aiQuota"] = quotaSnapshot60(false)
	a.ensureIslandDraft60()

	// Reconnect with a fresh snapshot: untouched fields follow native state.
	reconnect := map[string]any{
		"settings":    nativeIslandSettings60(20, "Mini", true, false, false),
		"aiQuota":     quotaSnapshot60(true),
		"pendingPage": "",
	}
	a.ApplyPacket(nil, false, "pipe closed")
	if a.islandDraft.cornerRadius != 38 {
		t.Fatalf("nil packet must keep last native value, got %v", a.islandDraft.cornerRadius)
	}
	a.ApplyPacket(reconnect, true, "")
	d := a.islandDraft
	if d.cornerRadius != 20 || d.sizeMode != "mini" || !d.hideFullscreen {
		t.Fatalf("untouched native fields did not follow reconnect: %+v", d)
	}
	if d.modules["devices"] || d.modules["verification"] || !d.modules["quota"] {
		t.Fatalf("untouched module fields did not follow reconnect: %#v", d.modules)
	}

	// A user edit made before the next snapshot is preserved as apply intent.
	d.cornerRadius = 44
	a.islandDraft = d
	a.ApplyPacket(reconnect, true, "")
	if a.islandDraft.cornerRadius != 44 {
		t.Fatalf("user radius intent was overwritten: %v", a.islandDraft.cornerRadius)
	}
	sent, _ := recordIslandWrites60(a)
	a.applyIsland60()
	if sent["MotionRadius"] != float64(44) {
		t.Fatalf("MotionRadius = %#v, want user intent 44", sent["MotionRadius"])
	}

	// Acknowledged apply advances the baseline; a later native edit is no longer
	// mistaken for the still-pending user value.
	afterAck := map[string]any{
		"settings":    nativeIslandSettings60(12, "Classic", false, true, true),
		"aiQuota":     quotaSnapshot60(false),
		"pendingPage": "",
	}
	a.ApplyPacket(afterAck, true, "")
	if a.islandDraft.cornerRadius != 12 {
		t.Fatalf("post-ack native edit not adopted: %v", a.islandDraft.cornerRadius)
	}
}

func TestIslandDraft60RejectedWriteDoesNotRewriteNativeOnReopen(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageIsland60
	a.State["settings"] = nativeIslandSettings60(38, "Classic", false, true, true)
	a.ensureIslandDraft60()
	d := a.islandDraft
	d.cornerRadius = 44
	a.islandDraft = d
	a.onRequest = func(name string, value any) (map[string]any, error) {
		if payload, ok := value.(map[string]any); ok && payload["key"] == "MotionRadius" {
			return map[string]any{"success": false}, nil
		}
		return map[string]any{"success": true}, nil
	}
	a.applyIsland60()

	// The rejected attempt was written to the local mirror; a fresh open must
	// still read the live native radius and ignore that stale mirror.
	reopened := &App{
		Prefs:     prefs.Default(),
		Data:      a.Data,
		State:     map[string]any{"settings": nativeIslandSettings60(38, "Classic", false, true, true)},
		Connected: true,
	}
	reopened.ensureIslandDraft60()
	if reopened.islandDraft.cornerRadius != 38 {
		t.Fatalf("reopen used rejected local radius %v instead of native 38", reopened.islandDraft.cornerRadius)
	}
}
