package ui

import (
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"dotisle/settings/prefs"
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
	if sent["IslandTopGap"] != 12.0 || sent["IslandDualSatellite"] != true || len(sent["IslandModuleOrder"].([]string)) != 5 {
		t.Fatalf("native top gap, dual mode or order was not submitted: %#v", sent)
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
	if want := "原生设置已应用"; a.toast != want {
		t.Fatalf("toast = %q, want %q", a.toast, want)
	}
	if strings.Contains(a.toast, "保存在控制中心") {
		t.Fatalf("toast must not contain legacy local-only suffix: %q", a.toast)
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
	if strings.Contains(a.toast, "保存在控制中心") {
		t.Fatalf("preview-only toast must not contain legacy local-only suffix: %q", a.toast)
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

func TestIslandApply60ExactNativeKeys(t *testing.T) {
	a := applyTestApp60(t)
	a.islandDraft.modules["devices"] = false
	a.islandDraft.modules["verification"] = false
	a.islandDraft.order = []string{"focus", "music", "devices", "verification", "quota"}
	a.islandDraft.dirty = true

	got := map[string]any{}
	a.onRequest = func(name string, value any) (map[string]any, error) {
		if name == "update" {
			payload := value.(map[string]any)
			got[payload["key"].(string)] = payload["value"]
		}
		return map[string]any{"success": true}, nil
	}
	a.applyIsland60()

	if got["DeviceRemindersEnabled"] != false {
		t.Fatalf("DeviceRemindersEnabled = %#v, want false", got["DeviceRemindersEnabled"])
	}
	if got["VerificationCodeEnabled"] != false {
		t.Fatalf("VerificationCodeEnabled = %#v, want false", got["VerificationCodeEnabled"])
	}
	order, ok := got["IslandModuleOrder"].([]string)
	if !ok || len(order) != 5 || order[0] != "focus" || order[1] != "music" {
		t.Fatalf("IslandModuleOrder = %#v, want 5-item reordered slice starting with focus, music", got["IslandModuleOrder"])
	}
	for _, forbidden := range []string{"MusicVisible", "FocusVisible", "TodoIslandEnabled"} {
		if _, exists := got[forbidden]; exists {
			t.Fatalf("unexpected synthetic IPC key %q in payload: %#v", forbidden, got)
		}
	}
}
