package ui

import (
	"encoding/json"
	"errors"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"dotisle/settings/prefs"
	"github.com/egoist/mygo/ui"
)

func applyTestApp60(t *testing.T) *App {
	t.Helper()
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageIsland60
	a.State["aiQuota"] = map[string]any{
		"settings": map[string]any{"enabled": false, "fiveHour": float64(20), "weekly": float64(10), "relayCurrency": "USD"},
	}
	a.ensureIslandDraft60()
	return a
}

func TestIslandApply60NativeAcknowledged(t *testing.T) {
	a := applyTestApp60(t)
	sent := map[string]any{}
	a.onRequest = func(name string, value any) (map[string]any, error) {
		if name == "update" {
			payload := value.(map[string]any)
			sent[payload["key"].(string)] = payload["value"]
		}
		if name == "aiQuotaConfigure" {
			sent["aiQuotaConfigure"] = value
		}
		return map[string]any{"success": true}, nil
	}
	a.applyIsland60()
	if _, ok := sent["TodoIslandEnabled"]; ok {
		t.Fatal("focus/hydration row must not write TodoIslandEnabled")
	}
	if _, ok := sent["MotionGap"]; ok {
		t.Fatal("top-gap setting must not write the morph gap")
	}
	if sent["IslandTopGap"] != 12.0 || sent["IslandDualSatellite"] != true || len(sent["IslandModuleOrder"].([]string)) != 6 {
		t.Fatalf("native top gap, dual mode or order was not submitted: %#v", sent)
	}
	if sent["ClipboardEnabled"] != true {
		t.Fatalf("ClipboardEnabled = %#v, want true", sent["ClipboardEnabled"])
	}
	if sent["MotionRadius"] != float64(38) {
		t.Fatalf("MotionRadius = %#v, want 38", sent["MotionRadius"])
	}
	if sent["IslandSizeMode"] != "Classic" {
		t.Fatalf("IslandSizeMode = %#v", sent["IslandSizeMode"])
	}
	if _, ok := sent["aiQuotaConfigure"]; ok {
		t.Fatal("unchanged AI quota row must not be sent")
	}
	if want := "原生设置已应用；音乐和专注可见性保存在控制中心"; a.toast != want {
		t.Fatalf("toast = %q, want %q", a.toast, want)
	}
	raw, err := os.ReadFile(filepath.Join(a.Data, "island-editor.json"))
	if err != nil {
		t.Fatal(err)
	}
	var saved prefs.IslandEditor
	if err := json.Unmarshal(raw, &saved); err != nil {
		t.Fatal(err)
	}
	if saved.TopGap != 12 || saved.ExpandedCornerRadius != 38 || !saved.DualSatellite {
		t.Fatalf("saved preview draft = %+v", saved)
	}
}

func TestIslandApply60PreviewOnly(t *testing.T) {
	a := applyTestApp60(t)
	commands := []string{}
	a.onCommand = func(name string, value any) {
		key := ""
		if payload, ok := value.(map[string]any); ok {
			key, _ = payload["key"].(string)
		}
		commands = append(commands, name+":"+key)
	}
	a.applyIsland60()
	for _, command := range commands {
		if strings.Contains(command, "TodoIslandEnabled") {
			t.Fatalf("focus/hydration row wrote %s", command)
		}
		if strings.Contains(command, "MotionGap") {
			t.Fatalf("top-gap preview wrote %s", command)
		}
		if strings.Contains(command, "aiQuotaConfigure") {
			t.Fatalf("unchanged AI quota row wrote %s", command)
		}
	}
	if !strings.Contains(a.toast, "设置请求已发送") || strings.Contains(a.toast, "原生设置已应用") {
		t.Fatalf("preview-only toast must not claim application: %q", a.toast)
	}
}

func TestIslandApply60PersistenceFailure(t *testing.T) {
	a := applyTestApp60(t)
	if err := os.Mkdir(filepath.Join(a.Data, "island-editor.json"), 0o755); err != nil {
		t.Fatal(err)
	}
	a.onRequest = func(name string, value any) (map[string]any, error) {
		return map[string]any{"success": true}, nil
	}
	a.applyIsland60()
	if !strings.Contains(a.toast, "原生设置已应用") || !strings.Contains(a.toast, "本地预览保存失败") {
		t.Fatalf("persistence failure toast = %q", a.toast)
	}
}

func TestIslandApply60NativeFailure(t *testing.T) {
	a := applyTestApp60(t)
	a.onRequest = func(name string, value any) (map[string]any, error) {
		if payload, ok := value.(map[string]any); ok && payload["key"] == "MotionRadius" {
			return map[string]any{"success": false}, nil
		}
		return map[string]any{"success": true}, nil
	}
	a.applyIsland60()
	if !strings.Contains(a.toast, "展开圆角") || !strings.Contains(a.toast, "本地预览已保存") {
		t.Fatalf("native failure toast = %q", a.toast)
	}
	if strings.Contains(a.toast, "原生设置已应用") {
		t.Fatalf("failure toast claims success: %q", a.toast)
	}
}

func TestIslandApply60QuotaChangePreservesSnapshot(t *testing.T) {
	a := applyTestApp60(t)
	a.State["aiQuota"] = map[string]any{
		"settings": map[string]any{"enabled": false, "fiveHour": float64(42), "weekly": float64(17), "relayCurrency": "CNY"},
	}
	d := a.islandDraft
	d.modules["quota"] = true
	d.dirty = true
	a.islandDraft = d
	var configured map[string]any
	a.onRequest = func(name string, value any) (map[string]any, error) {
		if name == "aiQuotaConfigure" {
			configured = value.(map[string]any)
		}
		return map[string]any{"success": true}, nil
	}
	a.applyIsland60()
	if configured == nil {
		t.Fatal("changed AI quota row was not sent")
	}
	if configured["enabled"] != true {
		t.Fatalf("enabled = %#v, want true", configured["enabled"])
	}
	if configured["fiveHour"] != 42 || configured["weekly"] != 17 || configured["relayCurrency"] != "CNY" {
		t.Fatalf("thresholds/currency were not preserved: %#v", configured)
	}
}

func TestIslandApply60QuotaChangeBlockedWithoutSnapshot(t *testing.T) {
	cases := []struct {
		name  string
		state any
		want  string
	}{
		{"missing", nil, "缺少当前设置快照"},
		{"incomplete", map[string]any{"settings": map[string]any{"enabled": false}}, "当前设置快照不完整"},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			a := applyTestApp60(t)
			if tc.state == nil {
				delete(a.State, "aiQuota")
			} else {
				a.State["aiQuota"] = tc.state
			}
			a.islandDraft = islandDraft60{}
			a.ensureIslandDraft60()
			d := a.islandDraft
			d.modules["quota"] = true
			d.dirty = true
			a.islandDraft = d
			configured := false
			a.onRequest = func(name string, value any) (map[string]any, error) {
				if name == "aiQuotaConfigure" {
					configured = true
				}
				return map[string]any{"success": true}, nil
			}
			a.applyIsland60()
			if configured {
				t.Fatal("quota change without a usable snapshot must not be sent")
			}
			if !strings.Contains(a.toast, tc.want) || !strings.Contains(a.toast, "未提交") {
				t.Fatalf("toast = %q, want %q and unsubmitted", a.toast, tc.want)
			}
			if strings.Contains(a.toast, "原生设置已应用") {
				t.Fatalf("blocked quota change claims success: %q", a.toast)
			}
		})
	}
}

func TestIslandApply60InFlightGuardAndDirtyRetention(t *testing.T) {
	a := applyTestApp60(t)
	a.islandDraft.dirty = true
	requestCount := 0
	nestedAttempted := false
	a.onRequest = func(name string, value any) (map[string]any, error) {
		requestCount++
		if !a.islandApplying {
			t.Fatal("islandApplying must be true while IPC requests are in flight")
		}
		if !a.islandDraft.dirty {
			t.Fatal("islandDraft.dirty must remain true while IPC requests are in flight")
		}
		if !nestedAttempted {
			nestedAttempted = true
			// Re-entrant apply call while in flight must be ignored.
			a.applyIsland60()
		}
		return map[string]any{"success": true}, nil
	}
	a.applyIsland60()
	if requestCount != 8 {
		t.Fatalf("expected 8 IPC requests from single apply sequence, got %d", requestCount)
	}
	if a.islandApplying {
		t.Fatal("islandApplying must clear after completion")
	}
	if a.islandDraft.dirty {
		t.Fatal("islandDraft.dirty must clear after full success with no newer edit")
	}
}

func TestIslandApply60TransportErrorLocalizedAndKeepsDirty(t *testing.T) {
	a := applyTestApp60(t)
	a.islandDraft.dirty = true
	a.onRequest = func(name string, value any) (map[string]any, error) {
		if payload, ok := value.(map[string]any); ok && payload["key"] == "MotionRadius" {
			return nil, errors.New("write \\\\.\\pipe\\LyricIsland: i/o timeout")
		}
		return map[string]any{"success": true}, nil
	}
	a.applyIsland60()
	if a.islandApplying {
		t.Fatal("islandApplying must clear after failure")
	}
	if !a.islandDraft.dirty {
		t.Fatal("islandDraft.dirty must remain true after transport failure")
	}
	if strings.Contains(a.toast, "i/o timeout") || strings.Contains(a.toast, `\\.\pipe\`) {
		t.Fatalf("toast leaked raw transport error: %q", a.toast)
	}
	if !strings.Contains(a.toast, "展开圆角（请求超时）") {
		t.Fatalf("toast = %q, want localized timeout failure", a.toast)
	}
}

func TestIslandHeader60ApplyingDisablesActions(t *testing.T) {
	RegisterFonts()
	a := applyTestApp60(t)
	a.State["pendingPage"] = ""
	a.islandApplying = true
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	if !tt.HasText("应用中…") {
		t.Fatalf("expected busy label 应用中… while islandApplying is true, got %v", tt.Texts())
	}
	if tt.HasText("应用更改") {
		t.Fatal("idle label 应用更改 should not render while islandApplying is true")
	}
	a.islandDraft.topGap = 20
	if err := tt.Click("重置默认"); err == nil && a.islandDraft.topGap != 20 {
		t.Fatal("重置默认 must be disabled while islandApplying is true")
	}
}
