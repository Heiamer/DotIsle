package widgetdeck

import "testing"

func TestCaptureReplaceUndoSnapshotPreservesCoordsStackAndEmptyDesktop(t *testing.T) {
	// 1. 空桌面必须忠实记录为空列表，绝不编造组件
	empty := CaptureReplaceUndoSnapshot("极简桌搭", nil, nil, 2)
	if !empty.Active || len(empty.Widgets) != 0 || len(empty.BuildRestorePayloads()) != 0 {
		t.Fatalf("empty desktop snapshot must stay empty: %+v", empty)
	}

	// 2. 真实组件快照深拷贝并保留 x/y/locked/stackId/stackOrder/targetDisplay/config/glass
	live := []any{
		map[string]any{
			"id":              "w-1",
			"kind":            "clock",
			"size":            "medium",
			"x":               120.0,
			"y":               80.0,
			"locked":          true,
			"stackId":         "stack-a",
			"stackOrder":      0.0,
			"stackAutoRotate": false,
			"targetDisplay":   "DISPLAY2",
			"revision":        5.0,
			"config":          map[string]any{"cardColor": "#2C76D6"},
		},
		map[string]any{"id": "bad-no-kind"}, // 脏数据应被忽略
	}
	glass := map[string]any{"blur": 0.6, "widgetTheme": "macos"}
	snap := CaptureReplaceUndoSnapshot("工作流桌搭", live, glass, 3)
	if !snap.Active || len(snap.Widgets) != 1 || snap.Glass["widgetTheme"] != "macos" {
		t.Fatalf("unexpected snapshot: %+v", snap)
	}

	// 修改原对象不应污染快照
	live[0].(map[string]any)["config"].(map[string]any)["cardColor"] = "#000000"
	glass["widgetTheme"] = "default"

	restored := snap.BuildRestorePayloads()
	if len(restored) != 1 {
		t.Fatalf("expected 1 restored payload, got %d", len(restored))
	}
	r := restored[0]
	if r["id"] != "w-1" || r["x"] != 120.0 || r["y"] != 80.0 || r["locked"] != true ||
		r["stackId"] != "stack-a" || r["targetDisplay"] != "DISPLAY2" || r["stackAutoRotate"] != false {
		t.Fatalf("restored payload lost critical fields: %+v", r)
	}
	if _, hasRev := r["revision"]; hasRev {
		t.Fatalf("restored payload should omit stale revision")
	}
	if r["config"].(map[string]any)["cardColor"] != "#2C76D6" {
		t.Fatalf("snapshot config was mutated by caller: %+v", r["config"])
	}
	if snap.Glass["widgetTheme"] != "macos" {
		t.Fatalf("snapshot glass was mutated by caller: %+v", snap.Glass)
	}
}
