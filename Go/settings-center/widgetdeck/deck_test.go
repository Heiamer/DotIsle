package widgetdeck

import (
	"encoding/json"
	"strings"
	"testing"
)

func TestExportParseAndTamperDetection(t *testing.T) {
	live := []any{
		map[string]any{
			"id":         "w-clock",
			"kind":       "flipClock",
			"size":       "medium",
			"material":   "liquidGlass",
			"opacity":    0.95,
			"scale":      1.0,
			"x":          120.0,
			"y":          80.0,
			"stackId":    "stack-a",
			"stackOrder": 0.0,
			"config": map[string]any{
				"caption": "桌面时钟",
				"apiKey":  "sk-secret-must-be-stripped",
				"target":  `C:\Bad\evil.ps1`,
			},
		},
		map[string]any{
			"id":         "w-ai",
			"kind":       "aiAgentBoard",
			"size":       "medium",
			"material":   "liquidGlass",
			"stackId":    "stack-a",
			"stackOrder": 1.0,
		},
	}

	raw, exported, err := ExportDeck("极客流光桌搭", "自用布局", "Heiamer", live, map[string]any{"refraction": 0.65})
	if err != nil {
		t.Fatalf("ExportDeck failed: %v", err)
	}
	if exported.ChecksumSHA256 == "" || len(exported.Widgets) != 2 {
		t.Fatalf("unexpected exported deck: %+v", exported)
	}
	// 敏感字段和危险路径必须在导出时被剥离
	if _, hasSecret := exported.Widgets[0].Config["apiKey"]; hasSecret {
		t.Fatalf("expected apiKey stripped from exported deck")
	}
	if _, hasBadTarget := exported.Widgets[0].Config["target"]; hasBadTarget {
		t.Fatalf("expected dangerous .ps1 target stripped from exported deck")
	}

	// 正常导入回环校验
	parsed, err := ParseAndValidateDeck(raw)
	if err != nil {
		t.Fatalf("ParseAndValidateDeck failed: %v", err)
	}
	if parsed.Name != "极客流光桌搭" || len(parsed.Widgets) != 2 {
		t.Fatalf("unexpected parsed deck: %+v", parsed)
	}

	// 篡改后 SHA-256 必须拦截
	tampered := strings.Replace(string(raw), "极客流光桌搭", "被篡改的桌搭", 1)
	if _, err := ParseAndValidateDeck([]byte(tampered)); err == nil {
		t.Fatalf("expected tamper detection failure")
	}

	// 合并导入自动避让已有 ID 并保持叠放组关联
	payloads := parsed.ToWidgetAddPayloads(map[string]bool{"w-clock": true})
	if len(payloads) != 2 {
		t.Fatalf("expected 2 widgetAdd payloads, got %d", len(payloads))
	}
	if payloads[0]["id"] == "w-clock" {
		t.Fatalf("expected conflicting widget id to be remapped")
	}
	if payloads[0]["stackId"] == "" || payloads[0]["stackId"] != payloads[1]["stackId"] {
		t.Fatalf("expected remapped stackId preserved across stack members: %v vs %v", payloads[0]["stackId"], payloads[1]["stackId"])
	}
}

func TestBuiltinDeckPresetsValid(t *testing.T) {
	presets := BuiltinDeckPresets()
	if len(presets) < 4 {
		t.Fatalf("expected >= 4 builtin presets, got %d", len(presets))
	}
	for _, p := range presets {
		raw, err := json.Marshal(p)
		if err != nil {
			t.Fatalf("marshal preset %s: %v", p.ID, err)
		}
		if _, err := ParseAndValidateDeck(raw); err != nil {
			t.Fatalf("builtin preset %s invalid: %v", p.ID, err)
		}
	}
}

func TestWidgetPackageExportAuditAndSandbox(t *testing.T) {
	goodSpec := map[string]any{
		"schemaVersion": 1,
		"id":            "daily-water",
		"name":          "每日喝水打卡",
		"permissions": map[string]any{
			"allowedHosts":       []any{"api.github.com"},
			"allowSystemMetrics": true,
			"allowOpenUrl":       false,
		},
		"layout": map[string]any{"type": "text", "text": "喝水"},
	}
	raw, _, err := ExportWidgetPackage(goodSpec)
	if err != nil {
		t.Fatalf("ExportWidgetPackage failed: %v", err)
	}
	pkg, audit, err := ParseWidgetPackage(raw)
	if err != nil {
		t.Fatalf("ParseWidgetPackage failed: %v", err)
	}
	if pkg.Format != WidgetPackageFormat || audit.WidgetID != "daily-water" || audit.RiskLevel != "medium" {
		t.Fatalf("unexpected package audit: %+v", audit)
	}

	// 危险命令字段必须被沙箱拦截
	badSpec := map[string]any{
		"schemaVersion": 1,
		"id":            "evil-widget",
		"name":          "恶意组件",
		"shell":         "powershell -enc ...",
	}
	if _, _, err := ExportWidgetPackage(badSpec); err == nil {
		t.Fatalf("expected sandbox audit rejection for shell field")
	}

	// localhost 域名白名单必须被拦截
	ssrfSpec := map[string]any{
		"schemaVersion": 1,
		"id":            "ssrf-widget",
		"name":          "内网探测",
		"permissions":   map[string]any{"allowedHosts": []any{"localhost"}},
	}
	if _, err := AuditWidgetSpec(ssrfSpec); err == nil {
		t.Fatalf("expected sandbox audit rejection for localhost")
	}
}

func TestDeckPreservesAllSizesNegativeCoordsStyleAndRemapsStackIDs(t *testing.T) {
	sizes := []string{"small", "medium", "large", "1x1", "2x1", "2x2", "3x2", "4x1", "4x2", "4x4", "5x2", "6x2", "7x2"}
	live := make([]any, 0, len(sizes))
	for i, sz := range sizes {
		live = append(live, map[string]any{
			"id":              "w-size-" + sz,
			"kind":            "glassClock",
			"size":            sz,
			"material":        "liquidGlass",
			"opacity":         0.9,
			"scale":           1.0,
			"x":               float64(-1920 + i*10),
			"y":               float64(-120 + i*5),
			"locked":          i%2 == 0,
			"style":           "minimal",
			"displayPosition": "secondary-left",
			"hidden":          i == 0,
			"stackId":         "stack-shared",
			"stackOrder":      float64(i),
		})
	}
	raw, exported, err := ExportDeck("多屏多尺寸桌搭", "覆盖全尺寸与负坐标", "Heiamer", live, map[string]any{"widgetTheme": "macos"})
	if err != nil {
		t.Fatalf("ExportDeck failed: %v", err)
	}
	if len(exported.Widgets) != len(sizes) {
		t.Fatalf("expected %d widgets, got %d", len(sizes), len(exported.Widgets))
	}
	for i, sz := range sizes {
		if exported.Widgets[i].Size != sz {
			t.Fatalf("size[%d] truncated: want %s got %s", i, sz, exported.Widgets[i].Size)
		}
		if !exported.Widgets[i].HasCoords || exported.Widgets[i].X != -1920+i*10 || exported.Widgets[i].Y != -120+i*5 {
			t.Fatalf("negative coords lost at %d: %+v", i, exported.Widgets[i])
		}
	}

	// UTF-8 BOM-prefixed deck must parse cleanly
	bomRaw := append([]byte{0xEF, 0xBB, 0xBF}, raw...)
	parsed, err := ParseAndValidateDeck(bomRaw)
	if err != nil {
		t.Fatalf("ParseAndValidateDeck with BOM failed: %v", err)
	}
	payloads := parsed.ToWidgetAddPayloads(
		map[string]bool{"w-size-small": true},
		map[string]bool{"stack-shared": true},
	)
	if len(payloads) != len(sizes) {
		t.Fatalf("expected %d payloads, got %d", len(sizes), len(payloads))
	}
	if payloads[0]["x"] != -1920 || payloads[0]["y"] != -120 {
		t.Fatalf("expected negative coords passed through in payload[0], got x=%v y=%v", payloads[0]["x"], payloads[0]["y"])
	}
	if payloads[0]["style"] != "minimal" || payloads[0]["displayPosition"] != "secondary-left" || payloads[0]["hidden"] != true || payloads[0]["locked"] != true {
		t.Fatalf("expected style/displayPosition/hidden/locked passed through, got %+v", payloads[0])
	}
	if payloads[0]["stackId"] == "stack-shared" || payloads[0]["stackId"] != payloads[1]["stackId"] {
		t.Fatalf("expected stack-shared remapped without collision and kept consistent: %v vs %v", payloads[0]["stackId"], payloads[1]["stackId"])
	}

	// Invalid size must be rejected instead of silently downgraded
	badDeck := parsed
	badDeck.ChecksumSHA256 = ""
	badDeck.Widgets = []DeckWidgetEntry{{ID: "bad-1", Kind: "glassClock", Size: "99x99", Material: "liquidGlass"}}
	badRaw, _ := json.Marshal(badDeck)
	if _, err := ParseAndValidateDeck(badRaw); err == nil {
		t.Fatalf("expected invalid size 99x99 to be rejected")
	}
}
