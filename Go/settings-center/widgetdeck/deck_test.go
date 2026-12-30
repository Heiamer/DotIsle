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

func buildNestedAddExpr(depth int) string {
	var sb strings.Builder
	sb.Grow(depth*7 + 1)
	for i := 0; i < depth; i++ {
		sb.WriteString("add(1,")
	}
	sb.WriteByte('1')
	for i := 0; i < depth; i++ {
		sb.WriteByte(')')
	}
	return sb.String()
}

func TestAuditWidgetSpecNumericExpressionDepthAndLength(t *testing.T) {
	makeSpec := func(field, expr string) map[string]any {
		return map[string]any{
			"schemaVersion": 1,
			"id":            "expr-audit",
			"name":          "表达式审计",
			"layout": map[string]any{
				"type": "ring",
				field:  expr,
			},
		}
	}

	// 合法 1-4 层、带 {{ ... }} 空白包裹、以及 16 层边界必须通过
	for _, validExpr := range []string{
		"ratio(state.cups, settings.goal)",
		"  {{ ratio(state.cups, settings.goal) }}  ",
		buildNestedAddExpr(16),
	} {
		if _, err := AuditWidgetSpec(makeSpec("value", validExpr)); err != nil {
			t.Fatalf("expected valid expr %q to pass AuditWidgetSpec: %v", validExpr, err)
		}
	}

	// 17 层边界、max 字段 17 层、超长（>256 字节）以及 8,500 层栈溢出载荷必须被拒绝
	for _, tc := range []struct {
		name  string
		field string
		expr  string
	}{
		{"depth17-value", "value", buildNestedAddExpr(17)},
		{"depth17-max", "max", buildNestedAddExpr(17)},
		{"overlong", "value", "add(" + strings.Repeat("1", 260) + ",1)"},
		{"depth8500", "value", buildNestedAddExpr(8500)},
	} {
		if _, err := AuditWidgetSpec(makeSpec(tc.field, tc.expr)); err == nil {
			t.Fatalf("expected %s to be rejected by AuditWidgetSpec", tc.name)
		}
	}

	// 通过 ParseWidgetPackage 导入 8,500 层嵌套组件包必须直接拒绝
	rawPkg, err := json.Marshal(WidgetPackage{
		Format:        WidgetPackageFormat,
		SchemaVersion: CurrentSchemaVer,
		Spec:          makeSpec("value", buildNestedAddExpr(8500)),
	})
	if err != nil {
		t.Fatalf("marshal malicious pkg: %v", err)
	}
	if _, _, err := ParseWidgetPackage(rawPkg); err == nil {
		t.Fatalf("expected ParseWidgetPackage to reject 8500-depth expression payload")
	}
}

func TestIsSafeDeckLaunchTargetAlignedWithCppPolicy(t *testing.T) {
	safeTargets := []string{
		"https://github.com/Heiamer/DotIsle",
		"https://api.example.com:8443/docs?page=1#top",
		`C:\Users\Demo\Documents\notes.txt`,
		`D:\Photos\vacation.png`,
		`/home/demo/notes.md`,
	}
	for _, target := range safeTargets {
		if !IsSafeDeckLaunchTarget(target) {
			t.Fatalf("expected safe target %q to be allowed", target)
		}
	}

	unsafeTargets := []string{
		"",
		"  https://example.com",
		"https://example.com  ",
		"https://user:pass@example.com/a",
		"http://example.com",
		"file://127.0.0.1/share/inert.txt",
		"ms-msdt:/id PCWDiagnostic",
		"javascript:alert(1)",
		`\\127.0.0.1\share\inert.txt`,
		`//127.0.0.1/share/inert.txt`,
		`\/127.0.0.1\share\inert.txt`,
		`/\127.0.0.1\share\inert.txt`,
		`\??\C:\Windows\System32\calc.exe`,
		`C:\demo\notes.txt:hiddenstream`,
		`C:\demo\..\Windows\notes.txt`,
		`C:\demo\inert.exe`,
		`C:\demo\inert.lnk`,
		`C:\demo\inert.msi`,
		`C:\demo\inert.bat.`,
		`C:\demo\inert.exe `,
		`C:\demo\sub.\notes.txt`,
		"C:\\demo\\bad\x00.txt",
		"C:\\demo\\bad\n.txt",
	}
	for _, target := range unsafeTargets {
		if IsSafeDeckLaunchTarget(target) {
			t.Fatalf("expected unsafe target %q to be rejected", target)
		}
	}
}

func TestDeckSanitizationStripsNestedTargetsItemsAndCaseVariantSecrets(t *testing.T) {
	// 1) ParseAndValidateDeck 必须剥离危险 target、尾随点号、混合斜杠 UNC、file:// 与 appFolder.items 嵌套危险项
	deck := DeckFile{
		Format:        DeckFormat,
		SchemaVersion: CurrentSchemaVer,
		ID:            "deck-sec-check",
		Name:          "安全清洗验证",
		Widgets: []DeckWidgetEntry{
			{
				ID:   "w-launcher-1",
				Kind: "launcher",
				Size: "small",
				Config: map[string]any{
					"target": `C:\demo\inert.exe`,
					"folder": `\/127.0.0.1\share\inert.txt`,
					"title":  "安全标题",
				},
			},
			{
				ID:   "w-launcher-2",
				Kind: "launcher",
				Size: "small",
				Config: map[string]any{
					"target": "file://127.0.0.1/share/inert.txt",
					"safe":   "https://github.com/Heiamer/DotIsle",
				},
			},
			{
				ID:   "w-folder-all-bad",
				Kind: "appFolder",
				Size: "medium",
				Config: map[string]any{
					"items": []any{
						`\\127.0.0.1\share\inert.bat`,
						`C:\demo\inert.exe`,
						`C:\demo\inert.bat.`,
						map[string]any{"name": "坏快捷方式", "target": `C:\demo\evil.lnk`},
						map[string]any{"name": "坏路径", "path": `C:\demo\evil.msi`},
					},
				},
			},
			{
				ID:   "w-folder-mixed",
				Kind: "appFolder",
				Size: "medium",
				Config: map[string]any{
					"items": []any{
						`\\127.0.0.1\share\inert.bat`,
						"https://github.com/Heiamer/DotIsle",
						map[string]any{"name": "合法文档", "path": `C:\Users\Demo\readme.md`, "AuthToken": "INERT_LEAK"},
					},
				},
			},
		},
	}
	digest, err := computeDeckDigest(deck)
	if err != nil {
		t.Fatalf("computeDeckDigest failed: %v", err)
	}
	deck.ChecksumSHA256 = digest
	raw, err := json.Marshal(deck)
	if err != nil {
		t.Fatalf("marshal deck: %v", err)
	}

	parsed, err := ParseAndValidateDeck(raw)
	if err != nil {
		t.Fatalf("ParseAndValidateDeck failed on valid signed deck: %v", err)
	}
	if _, has := parsed.Widgets[0].Config["target"]; has {
		t.Fatalf("expected .exe target stripped")
	}
	if _, has := parsed.Widgets[0].Config["folder"]; has {
		t.Fatalf("expected mixed-slash UNC folder stripped")
	}
	if parsed.Widgets[0].Config["title"] != "安全标题" {
		t.Fatalf("expected safe field preserved, got %+v", parsed.Widgets[0].Config)
	}
	if _, has := parsed.Widgets[1].Config["target"]; has {
		t.Fatalf("expected file:// target stripped")
	}
	if parsed.Widgets[2].Config != nil {
		if _, has := parsed.Widgets[2].Config["items"]; has {
			t.Fatalf("expected empty items key removed after stripping all unsafe items, got %+v", parsed.Widgets[2].Config)
		}
	}
	mixedItems, ok := parsed.Widgets[3].Config["items"].([]any)
	if !ok || len(mixedItems) != 2 {
		t.Fatalf("expected 2 safe items remaining in mixed folder, got %+v", parsed.Widgets[3].Config["items"])
	}
	if mixedItems[0] != "https://github.com/Heiamer/DotIsle" {
		t.Fatalf("expected https item preserved, got %v", mixedItems[0])
	}
	objItem, ok := mixedItems[1].(map[string]any)
	if !ok {
		t.Fatalf("expected safe object item preserved, got %T", mixedItems[1])
	}
	if _, leaked := objItem["AuthToken"]; leaked {
		t.Fatalf("expected AuthToken stripped from nested item")
	}

	// 2) ExportDeck 必须剥离嵌套与大小写变体凭据
	live := []any{
		map[string]any{
			"id":   "w-cred",
			"kind": "weather",
			"size": "small",
			"config": map[string]any{
				"AuthToken": "INERT_MARKER_TOKEN",
				"nested": map[string]any{
					"apiKey":    "INERT_MARKER_KEY",
					"X-Api-Key": "INERT_MARKER_HEADER",
					"safeNote":  "hello",
				},
			},
		},
	}
	exportedRaw, _, err := ExportDeck("Verify Export", "", "tester", live, nil)
	if err != nil {
		t.Fatalf("ExportDeck failed: %v", err)
	}
	exportedStr := string(exportedRaw)
	for _, marker := range []string{"INERT_MARKER_TOKEN", "INERT_MARKER_KEY", "INERT_MARKER_HEADER"} {
		if strings.Contains(exportedStr, marker) {
			t.Fatalf("expected credential marker %s stripped from ExportDeck output", marker)
		}
	}
	if !strings.Contains(exportedStr, "hello") {
		t.Fatalf("expected non-sensitive nested field preserved")
	}
}

func TestDeckDeclarativeSpecAuditEnforcement(t *testing.T) {
	badSpecObj := map[string]any{
		"schemaVersion": 1,
		"id":            "inert-decl",
		"name":          "Inert Declarative",
		"command":       "inert-marker",
		"permissions":   map[string]any{"allowedHosts": []any{"127.0.0.1"}},
		"layout":        map[string]any{"type": "text", "text": "x"},
	}
	badSpecBytes, _ := json.Marshal(badSpecObj)

	goodSpecObj := map[string]any{
		"schemaVersion": 1,
		"id":            "safe-decl",
		"name":          "安全声明式组件",
		"permissions":   map[string]any{"allowedHosts": []any{"api.github.com"}},
		"settings":      []any{map[string]any{"key": "goal", "type": "number", "default": 8}},
		"layout":        map[string]any{"type": "ring", "value": "ratio(state.cups, settings.goal)"},
	}
	goodSpecBytes, _ := json.Marshal(goodSpecObj)

	cases := []struct {
		name      string
		kind      string
		cfg       map[string]any
		wantAllow bool
	}{
		{"object-bad-declarative", "declarative", map[string]any{"declarativeSpec": badSpecObj}, false},
		{"string-bad-declarative", "declarative", map[string]any{"declarativeSpec": string(badSpecBytes)}, false},
		{"plugin-bad-declarative", "plugin", map[string]any{"declarativeSpec": badSpecObj}, false},
		{"invalid-json-string", "declarative", map[string]any{"declarativeSpec": "{not-json"}, false},
		{"missing-spec-declarative", "declarative", map[string]any{}, false},
		{"non-decl-kind-carrying-bad-spec", "weather", map[string]any{"declarativeSpec": badSpecObj}, false},
		{"object-good-declarative", "declarative", map[string]any{"declarativeSpec": goodSpecObj}, true},
		{"string-good-declarative", "declarative", map[string]any{"declarativeSpec": string(goodSpecBytes)}, true},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			deck := DeckFile{
				Format:        DeckFormat,
				SchemaVersion: CurrentSchemaVer,
				ID:            "deck-decl-audit",
				Name:          "声明式审计验证",
				Widgets: []DeckWidgetEntry{
					{ID: "w-1", Kind: tc.kind, Size: "medium", Config: tc.cfg},
				},
			}
			raw, err := json.Marshal(deck)
			if err != nil {
				t.Fatalf("marshal deck: %v", err)
			}
			_, parseErr := ParseAndValidateDeck(raw)
			if tc.wantAllow && parseErr != nil {
				t.Fatalf("expected ParseAndValidateDeck to allow %s, got: %v", tc.name, parseErr)
			}
			if !tc.wantAllow && parseErr == nil {
				t.Fatalf("expected ParseAndValidateDeck to reject %s", tc.name)
			}

			live := []any{
				map[string]any{"id": "w-1", "kind": tc.kind, "size": "medium", "config": tc.cfg},
			}
			_, _, exportErr := ExportDeck("Export Audit", "", "tester", live, nil)
			if tc.wantAllow && exportErr != nil {
				t.Fatalf("expected ExportDeck to allow %s, got: %v", tc.name, exportErr)
			}
			if !tc.wantAllow && exportErr == nil {
				t.Fatalf("expected ExportDeck to reject %s", tc.name)
			}
		})
	}
}
