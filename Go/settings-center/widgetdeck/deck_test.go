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

func TestSecurityBranchesForHostsPathsAndPackages(t *testing.T) {
	// 1) ParseWidgetPackage: SHA-256 篡改与缺失摘要拦截、错误格式与版本拦截
	goodSpec := map[string]any{
		"schemaVersion": 1,
		"id":            "sha-check",
		"name":          "校验组件",
		"layout":        map[string]any{"type": "text", "text": "hello"},
	}
	raw, _, err := ExportWidgetPackage(goodSpec)
	if err != nil {
		t.Fatalf("ExportWidgetPackage failed: %v", err)
	}
	tampered := strings.Replace(string(raw), "校验组件", "篡改组件", 1)
	if _, _, err := ParseWidgetPackage([]byte(tampered)); err == nil {
		t.Fatalf("expected tampered widget package SHA-256 rejection")
	}
	var noDigest map[string]any
	if err := json.Unmarshal(raw, &noDigest); err != nil {
		t.Fatalf("unmarshal raw package: %v", err)
	}
	delete(noDigest, "checksumSha256")
	noDigestBytes, _ := json.Marshal(noDigest)
	if _, _, err := ParseWidgetPackage(noDigestBytes); err == nil {
		t.Fatalf("expected missing checksumSha256 rejection")
	}
	if _, _, err := ParseWidgetPackage([]byte(`{"format":"wrong","schemaVersion":1,"checksumSha256":"abc","spec":{}}`)); err == nil {
		t.Fatalf("expected wrong package format rejection")
	}
	if _, _, err := ParseWidgetPackage([]byte(`{"format":"dotisle.widget.v1","schemaVersion":99,"checksumSha256":"abc","spec":{}}`)); err == nil {
		t.Fatalf("expected unsupported schemaVersion rejection")
	}

	// 2) isSafePublicHost 拦截 IPv4/IPv6 字面量、内网后缀、通配符、端口与空输入
	for _, bad := range []string{
		"",
		"localhost",
		"127.0.0.1",
		"10.0.0.1",
		"::1",
		"[::1]",
		"fe80::1",
		"printer.local",
		"svc.internal",
		"router.lan",
		"*.example.com",
		"https://api.github.com",
		"api.github.com:443",
		"singlelabel",
		".leading.com",
	} {
		if isSafePublicHost(bad) {
			t.Fatalf("expected isSafePublicHost(%q) == false", bad)
		}
	}
	if !isSafePublicHost("api.github.com") {
		t.Fatalf("expected isSafePublicHost(api.github.com) == true")
	}

	// 3) isDangerousLocalPath 拦截 UNC 路径、脚本扩展名与危险命令前缀
	for _, badPath := range []string{
		`\\server\share\tool.exe`,
		`//server/share/file`,
		`C:\Users\demo\run.bat`,
		`C:\Users\demo\run.cmd`,
		`C:\Users\demo\run.ps1`,
		`C:\Users\demo\run.vbs`,
		`C:\Users\demo\run.js`,
		`C:\Users\demo\run.hta`,
	} {
		if !isDangerousLocalPath(badPath) {
			t.Fatalf("expected isDangerousLocalPath(%q) == true", badPath)
		}
	}
	if isDangerousLocalPath("https://dotisle.dev") || isDangerousLocalPath("") {
		t.Fatalf("expected safe URL and empty string not flagged as dangerous local path")
	}

	// 4) ParseAndValidateDeck 格式版本、空组件、超限组件数与边界尺寸/材质归一化
	if _, err := ParseAndValidateDeck([]byte(`{"format":"bad","schemaVersion":1,"widgets":[{"kind":"clock"}]}`)); err == nil {
		t.Fatalf("expected wrong deck format rejection")
	}
	if _, err := ParseAndValidateDeck([]byte(`{"format":"dotisle.deck.v1","schemaVersion":9,"widgets":[{"kind":"clock"}]}`)); err == nil {
		t.Fatalf("expected unsupported deck schemaVersion rejection")
	}
	if _, err := ParseAndValidateDeck([]byte(`{"format":"dotisle.deck.v1","schemaVersion":1,"widgets":[]}`)); err == nil {
		t.Fatalf("expected empty widgets deck rejection")
	}
	tooMany := make([]DeckWidgetEntry, 0, MaxDeckWidgets+2)
	for i := 0; i < MaxDeckWidgets+2; i++ {
		tooMany = append(tooMany, DeckWidgetEntry{Kind: "clock", Size: "small"})
	}
	tooManyBytes, _ := json.Marshal(DeckFile{
		Format:        DeckFormat,
		SchemaVersion: CurrentSchemaVer,
		ID:            "too-many",
		Name:          "过多组件",
		Widgets:       tooMany,
	})
	if _, err := ParseAndValidateDeck(tooManyBytes); err == nil {
		t.Fatalf("expected deck exceeding MaxWidgetsPerDeck to be rejected")
	}

	// 5) sanitizeSize / sanitizeMaterial 覆盖全部合法与非法分支
	for _, sz := range []string{"small", "medium", "large"} {
		if sanitizeSize(sz) != sz {
			t.Fatalf("sanitizeSize(%q) mismatch", sz)
		}
	}
	if sanitizeSize("giant") != "medium" {
		t.Fatalf("expected invalid size fallback to medium")
	}
	for _, mat := range []string{"liquidGlass", "monetFrost", "colorCard", "solidDark", "solidLight"} {
		if sanitizeMaterial(mat) != mat {
			t.Fatalf("sanitizeMaterial(%q) mismatch", mat)
		}
	}
	if sanitizeMaterial("unknown") != "liquidGlass" {
		t.Fatalf("expected invalid material fallback to liquidGlass")
	}

	// 6) ExportDeck / ParseAndValidateDeck / AuditWidgetSpec 边界与重复追加 stackId 防串组
	if _, emptyDeck, err := ExportDeck("", "", "", nil, nil); err == nil && len(emptyDeck.Widgets) != 0 {
		t.Fatalf("expected 0 widgets for empty ExportDeck, got %d", len(emptyDeck.Widgets))
	}
	if _, err := ParseAndValidateDeck(nil); err == nil {
		t.Fatalf("expected ParseAndValidateDeck to reject empty input")
	}
	if _, err := ParseAndValidateDeck([]byte(`{bad`)); err == nil {
		t.Fatalf("expected ParseAndValidateDeck to reject invalid JSON")
	}
	if _, err := ParseAndValidateDeck([]byte(`{"format":"dotisle-deck","schemaVersion":1,"name":"","widgets":[{"kind":"clock"}]}`)); err == nil {
		t.Fatalf("expected ParseAndValidateDeck to reject empty name")
	}
	if _, err := ParseAndValidateDeck([]byte(`{"format":"dotisle-deck","schemaVersion":1,"name":"n","widgets":[{"kind":""}]}`)); err == nil {
		t.Fatalf("expected ParseAndValidateDeck to reject empty widget kind")
	}
	if _, err := AuditWidgetSpec(nil); err == nil {
		t.Fatalf("expected AuditWidgetSpec to reject empty spec")
	}
	if _, err := AuditWidgetSpec(map[string]any{"id": "!", "name": ""}); err == nil {
		t.Fatalf("expected AuditWidgetSpec to reject invalid id/name")
	}
	// 重复追加同一 deck.ID 时 stackId 必须避开已占用的 stack-<deckID>-1
	preset := BuiltinDeckPresets()[0]
	deckWithStack := DeckFile{
		ID:   preset.ID,
		Name: "叠放测试",
		Widgets: []DeckWidgetEntry{
			{ID: "w1", Kind: "clock", Size: "small", HasCoords: true, X: 100, Y: 200, Locked: true, StackID: "s1", StackOrder: 0},
			{ID: "w2", Kind: "weather", Size: "small", HasCoords: true, X: 100, Y: 200, Locked: true, StackID: "s1", StackOrder: 1},
		},
	}
	first := deckWithStack.ToWidgetAddPayloads(nil)
	occupied := map[string]bool{}
	for _, item := range first {
		if id, ok := item["id"].(string); ok {
			occupied[id] = true
		}
		if sid, ok := item["stackId"].(string); ok {
			occupied[sid] = true
		}
	}
	second := deckWithStack.ToWidgetAddPayloads(occupied)
	if second[0]["stackId"] == first[0]["stackId"] {
		t.Fatalf("expected repeated append to allocate distinct stackId, both got %v", second[0]["stackId"])
	}
	if second[0]["stackId"] != second[1]["stackId"] {
		t.Fatalf("expected members within second append to share stackId: %v vs %v", second[0]["stackId"], second[1]["stackId"])
	}
	if second[0]["x"] != 100 || second[0]["y"] != 200 || second[0]["locked"] != true {
		t.Fatalf("expected coords and locked preserved: %+v", second[0])
	}
}
