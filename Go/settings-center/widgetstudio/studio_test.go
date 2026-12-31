package widgetstudio

import (
	"context"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"sync/atomic"
	"testing"
)

func TestBuiltinTemplatesAllValidAndExportable(t *testing.T) {
	tpls := BuiltinTemplates()
	if len(tpls) != 3 {
		t.Fatalf("expected 3 builtin templates, got %d", len(tpls))
	}
	for _, tpl := range tpls {
		summary, issues := ValidateSpec(tpl.SpecJSON)
		if len(issues) != 0 {
			t.Fatalf("template %s failed validation: %+v", tpl.ID, issues)
		}
		if summary == nil || summary.ID == "" || summary.Name == "" || summary.NodeCount == 0 {
			t.Fatalf("template %s returned incomplete summary: %+v", tpl.ID, summary)
		}
		payload, _, err := BuildWidgetAddPayload(tpl.SpecJSON, tpl.DefaultSize, "liquidGlass", 0.95)
		if err != nil {
			t.Fatalf("BuildWidgetAddPayload(%s) failed: %v", tpl.ID, err)
		}
		if payload["kind"] != "declarative" {
			t.Fatalf("expected declarative kind, got %v", payload["kind"])
		}
		pkgBytes, _, err := ExportDotIsleWidget(tpl.SpecJSON)
		if err != nil {
			t.Fatalf("ExportDotIsleWidget(%s) failed: %v", tpl.ID, err)
		}
		restored, _, err := ImportDotIsleWidget(pkgBytes)
		if err != nil {
			t.Fatalf("ImportDotIsleWidget(%s) failed: %v", tpl.ID, err)
		}
		if _, rIssues := ValidateSpec(restored); len(rIssues) != 0 {
			t.Fatalf("restored template %s invalid: %+v", tpl.ID, rIssues)
		}
	}
}

func TestValidateSpecRejectsDangerousNodesAndHosts(t *testing.T) {
	badNode := `{
		"schemaVersion": 1,
		"id": "bad-webview",
		"name": "非法组件",
		"layout": {"type": "webview", "text": "x"}
	}`
	if _, issues := ValidateSpec(badNode); len(issues) == 0 {
		t.Fatalf("expected webview primitive to be rejected")
	}

	badHost := `{
		"schemaVersion": 1,
		"id": "bad-host",
		"name": "内网越权",
		"permissions": {"allowedHosts": ["127.0.0.1"]},
		"layout": {"type": "text", "text": "hi"}
	}`
	if _, issues := ValidateSpec(badHost); len(issues) == 0 {
		t.Fatalf("expected loopback host to be rejected by sandbox")
	}
}

func TestGenerateWidgetOpenAICompatibleWithAutoRepair(t *testing.T) {
	var calls atomic.Int32
	validJSON := BuiltinTemplates()[0].SpecJSON

	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/v1/chat/completions" {
			http.Error(w, "wrong path", http.StatusNotFound)
			return
		}
		if r.Header.Get("Authorization") != "Bearer test-secret" {
			http.Error(w, "missing auth", http.StatusUnauthorized)
			return
		}
		n := calls.Add(1)
		w.Header().Set("Content-Type", "application/json")
		content := "```json\n{\"schemaVersion\":1,\"id\":\"bad-1\",\"name\":\"坏草稿\",\"layout\":{\"type\":\"webview\"}}\n```"
		if n >= 2 {
			content = "```json\n" + validJSON + "\n```"
		}
		_ = json.NewEncoder(w).Encode(map[string]any{
			"choices": []map[string]any{
				{"message": map[string]any{"content": content}},
			},
		})
	}))
	defer srv.Close()

	cfg := ProviderConfig{
		Provider: ProviderOpenAICompatible,
		BaseURL:  srv.URL + "/v1",
		APIKey:   "test-secret",
		Model:    "gpt-4o-mini",
	}
	res, err := GenerateWidget(context.Background(), srv.Client(), cfg, "做一个喝水组件", "")
	if err != nil {
		t.Fatalf("GenerateWidget failed: %v", err)
	}
	if len(res.Issues) != 0 {
		t.Fatalf("expected repaired result with zero issues, got %+v", res.Issues)
	}
	if !res.Repaired || res.Attempts != 2 {
		t.Fatalf("expected auto-repair on attempt 2, got repaired=%v attempts=%d", res.Repaired, res.Attempts)
	}
	if res.Summary == nil || res.Summary.ID != "dotisle-water-tracker" {
		t.Fatalf("unexpected summary: %+v", res.Summary)
	}
}

func TestGenerateWidgetAnthropic(t *testing.T) {
	validJSON := BuiltinTemplates()[1].SpecJSON
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/v1/messages" {
			http.Error(w, "wrong path", http.StatusNotFound)
			return
		}
		if r.Header.Get("x-api-key") != "ant-key" {
			http.Error(w, "missing x-api-key", http.StatusUnauthorized)
			return
		}
		w.Header().Set("Content-Type", "application/json")
		_ = json.NewEncoder(w).Encode(map[string]any{
			"content": []map[string]any{
				{"type": "text", "text": validJSON},
			},
		})
	}))
	defer srv.Close()

	cfg := ProviderConfig{
		Provider: ProviderAnthropic,
		BaseURL:  srv.URL,
		APIKey:   "ant-key",
		Model:    "claude-3-5-sonnet-latest",
	}
	res, err := GenerateWidget(context.Background(), srv.Client(), cfg, "冲刺进度卡", "")
	if err != nil {
		t.Fatalf("Anthropic GenerateWidget failed: %v", err)
	}
	if len(res.Issues) != 0 || res.Attempts != 1 {
		t.Fatalf("expected clean first attempt, got issues=%+v attempts=%d", res.Issues, res.Attempts)
	}
}

func TestProviderEndpointSecurity(t *testing.T) {
	if err := (ProviderConfig{BaseURL: "http://example.com/v1"}).ValidateEndpoint(); err == nil {
		t.Fatalf("expected non-loopback http endpoint to be rejected")
	}
	if err := (ProviderConfig{BaseURL: "http://127.0.0.1:11434/v1"}).ValidateEndpoint(); err != nil {
		t.Fatalf("expected loopback Ollama endpoint to be allowed: %v", err)
	}
	if err := (ProviderConfig{BaseURL: "https://api.deepseek.com/v1"}).ValidateEndpoint(); err != nil {
		t.Fatalf("expected https endpoint to be allowed: %v", err)
	}
}

func TestStudioWorkspacePersistence(t *testing.T) {
	ws := NewStudioWorkspace(t.TempDir())
	cfg := ProviderConfig{
		Provider: ProviderOpenAICompatible,
		BaseURL:  "https://api.deepseek.com/v1",
		APIKey:   "sk-local-only",
		Model:    "deepseek-chat",
	}
	if err := ws.SaveProvider(cfg); err != nil {
		t.Fatalf("SaveProvider failed: %v", err)
	}
	loadedCfg := ws.LoadProvider()
	if loadedCfg.BaseURL != cfg.BaseURL || loadedCfg.Model != cfg.Model || loadedCfg.APIKey != cfg.APIKey {
		t.Fatalf("provider mismatch: %+v", loadedCfg)
	}

	drafts, err := ws.SaveDraft(DraftRecord{
		ID:       "my-water",
		Name:     "我的喝水卡",
		Prompt:   "做一个喝水组件",
		Size:     "medium",
		SpecJSON: BuiltinTemplates()[0].SpecJSON,
	})
	if err != nil || len(drafts) != 1 {
		t.Fatalf("SaveDraft failed: err=%v drafts=%d", err, len(drafts))
	}
	if got := ws.LoadDrafts(); len(got) != 1 || !strings.Contains(got[0].SpecJSON, "dotisle-water-tracker") {
		t.Fatalf("LoadDrafts mismatch: %+v", got)
	}
	afterDel, err := ws.DeleteDraft("my-water")
	if err != nil || len(afterDel) != 0 {
		t.Fatalf("DeleteDraft failed: err=%v len=%d", err, len(afterDel))
	}
}

func TestValidateNodeDepthAndCountLimits(t *testing.T) {
	// 深度 > 12 拦截
	node := map[string]any{"type": "text", "text": "leaf"}
	for i := 0; i < 14; i++ {
		node = map[string]any{"type": "box", "children": []any{node}}
	}
	deepSpec, _ := json.Marshal(map[string]any{
		"schemaVersion": 1,
		"id":            "deep-widget",
		"name":          "超深组件",
		"layout":        node,
	})
	if _, issues := ValidateSpec(string(deepSpec)); len(issues) == 0 {
		t.Fatalf("expected node depth > 12 to be rejected")
	}

	// 节点总数 > 128 拦截
	children := make([]any, 0, 132)
	for i := 0; i < 132; i++ {
		children = append(children, map[string]any{"type": "text", "text": "item"})
	}
	wideSpec, _ := json.Marshal(map[string]any{
		"schemaVersion": 1,
		"id":            "wide-widget",
		"name":          "超多节点组件",
		"layout":        map[string]any{"type": "column", "children": children},
	})
	if _, issues := ValidateSpec(string(wideSpec)); len(issues) == 0 {
		t.Fatalf("expected node count > 128 to be rejected")
	}

	// children 非数组与节点非对象拦截
	badChildren := `{"schemaVersion":1,"id":"bad-ch","name":"坏子节点","layout":{"type":"column","children":"not-array"}}`
	if _, issues := ValidateSpec(badChildren); len(issues) == 0 {
		t.Fatalf("expected non-array children to be rejected")
	}
	badLayout := `{"schemaVersion":1,"id":"bad-lay","name":"坏布局","layout":"not-an-object"}`
	if _, issues := ValidateSpec(badLayout); len(issues) == 0 {
		t.Fatalf("expected non-object layout to be rejected")
	}
}

func TestInvokeModelTruncationAndErrorStatusCodes(t *testing.T) {
	// 异常状态码（500）拦截
	errSrv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		http.Error(w, "upstream failure", http.StatusInternalServerError)
	}))
	defer errSrv.Close()

	_, err := GenerateWidget(context.Background(), errSrv.Client(), ProviderConfig{
		Provider: ProviderOpenAICompatible,
		BaseURL:  errSrv.URL + "/v1",
		APIKey:   "k",
		Model:    "m",
	}, "test prompt", "")
	if err == nil {
		t.Fatalf("expected 500 error status code to fail GenerateWidget")
	}

	// 响应体超过 512 KiB 被截断导致 JSON 不完整而被安全拒绝，不发生 OOM/panic
	hugeSrv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(`{"choices":[{"message":{"content":"` + strings.Repeat("A", 600*1024) + `"}}]}`))
	}))
	defer hugeSrv.Close()

	_, err = GenerateWidget(context.Background(), hugeSrv.Client(), ProviderConfig{
		Provider: ProviderOpenAICompatible,
		BaseURL:  hugeSrv.URL + "/v1",
		APIKey:   "k",
		Model:    "m",
	}, "huge payload", "")
	if err == nil {
		t.Fatalf("expected >512KiB truncated response to return decode error")
	}
}

func TestWorkspaceCorruptedJSONRecoveryAndBuildPayloadFallbacks(t *testing.T) {
	dir := t.TempDir()
	ws := NewStudioWorkspace(dir)

	// 写入损坏的 provider 与 drafts JSON，验证恢复为安全默认值
	if err := os.MkdirAll(ws.Dir, 0o755); err != nil {
		t.Fatalf("MkdirAll: %v", err)
	}
	if err := writeFileAtomic(filepath.Join(ws.Dir, "provider.json"), []byte("{corrupted-provider"), 0o600); err != nil {
		t.Fatalf("writeFileAtomic provider: %v", err)
	}
	if err := writeFileAtomic(filepath.Join(ws.Dir, "drafts.json"), []byte("{corrupted-drafts"), 0o600); err != nil {
		t.Fatalf("writeFileAtomic drafts: %v", err)
	}
	defProv := ws.LoadProvider()
	if defProv.Provider == "" || defProv.BaseURL == "" {
		t.Fatalf("expected default provider fallback on corrupted json, got %+v", defProv)
	}
	if drafts := ws.LoadDrafts(); len(drafts) != 0 {
		t.Fatalf("expected empty drafts on corrupted json, got %d", len(drafts))
	}

	// 重复保存同 ID 草稿应原地更新，空 ID 应自动生成
	validSpec := BuiltinTemplates()[0].SpecJSON
	d1, err := ws.SaveDraft(DraftRecord{Name: "自动ID", SpecJSON: validSpec})
	if err != nil || len(d1) != 1 || d1[0].ID == "" {
		t.Fatalf("SaveDraft auto-id failed: err=%v drafts=%+v", err, d1)
	}
	d2, err := ws.SaveDraft(DraftRecord{ID: d1[0].ID, Name: "更新名称", SpecJSON: validSpec})
	if err != nil || len(d2) != 1 || d2[0].Name != "更新名称" {
		t.Fatalf("SaveDraft update failed: err=%v drafts=%+v", err, d2)
	}
	// 删除不存在 ID 保持现有草稿
	d3, err := ws.DeleteDraft("non-existent")
	if err != nil || len(d3) != 1 {
		t.Fatalf("DeleteDraft unknown id failed: err=%v len=%d", err, len(d3))
	}

	// BuildWidgetAddPayload 边界回退（非法尺寸、材质、透明度）
	payload, _, err := BuildWidgetAddPayload(validSpec, "invalid-size", "invalid-mat", 9.9)
	if err != nil {
		t.Fatalf("BuildWidgetAddPayload fallback failed: %v", err)
	}
	if payload["size"] != "medium" || payload["material"] != "liquidGlass" || payload["opacity"] != 1.0 {
		t.Fatalf("unexpected BuildWidgetAddPayload fallback: %+v", payload)
	}
	if _, _, err := BuildWidgetAddPayload("{bad-json", "small", "solidDark", 0.5); err == nil {
		t.Fatalf("expected invalid spec to fail BuildWidgetAddPayload")
	}
	if _, _, err := ExportDotIsleWidget("{bad-json"); err == nil {
		t.Fatalf("expected invalid spec to fail ExportDotIsleWidget")
	}
	if _, _, err := ImportDotIsleWidget([]byte("{bad-json")); err == nil {
		t.Fatalf("expected invalid package to fail ImportDotIsleWidget")
	}

	// ExtractJSONSpec 覆盖裸文本、代码块与截断情况
	if got, err := ExtractJSONSpec("prefix {\"a\":1} suffix"); err != nil || !strings.Contains(got, `"a": 1`) {
		t.Fatalf("ExtractJSONSpec brace extraction mismatch: got=%q err=%v", got, err)
	}
	if _, err := ExtractJSONSpec("no json here"); err == nil {
		t.Fatalf("expected ExtractJSONSpec to fail when no JSON object present")
	}
	// 覆盖 asNumber / isSafeID / firstNonEmpty 与 RepairWidget 边界
	if n, ok := asNumber(int(7)); !ok || n != 7 {
		t.Fatalf("asNumber(int) failed")
	}
	if n, ok := asNumber(float64(9)); !ok || n != 9 {
		t.Fatalf("asNumber(float64) failed")
	}
	if n, ok := asNumber(json.Number("3.5")); !ok || n != 3.5 {
		t.Fatalf("asNumber(json.Number) failed")
	}
	if _, ok := asNumber("nope"); ok {
		t.Fatalf("asNumber(string) should fail")
	}
	// Anthropic 非 200 状态码与空内容拦截
	anthErrSrv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		http.Error(w, "anthropic overloaded", http.StatusServiceUnavailable)
	}))
	defer anthErrSrv.Close()
	if _, err := GenerateWidget(context.Background(), anthErrSrv.Client(), ProviderConfig{
		Provider: ProviderAnthropic,
		BaseURL:  anthErrSrv.URL,
		APIKey:   "k",
		Model:    "claude-3-5-sonnet-latest",
	}, "test anthropic err", ""); err == nil {
		t.Fatalf("expected Anthropic 503 error to fail GenerateWidget")
	}
	// OpenAI 空 choices 拦截
	emptyChoiceSrv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(`{"choices":[]}`))
	}))
	defer emptyChoiceSrv.Close()
	if _, err := GenerateWidget(context.Background(), emptyChoiceSrv.Client(), ProviderConfig{
		Provider: ProviderOpenAICompatible,
		BaseURL:  emptyChoiceSrv.URL + "/v1",
		APIKey:   "k",
		Model:    "m",
	}, "test empty choices", ""); err == nil {
		t.Fatalf("expected empty choices to fail GenerateWidget")
	}
	if isSafeID("a") || isSafeID("bad id!") || !isSafeID("good-id_1") {
		t.Fatalf("isSafeID boundary check failed")
	}
	if _, issues := ValidateSpec(`{"schemaVersion":1,"id":"many-hosts","name":"多域名","permissions":{"allowedHosts":["a.com","b.com","c.com","d.com","e.com","f.com","g.com","h.com","i.com"]},"layout":{"type":"text","text":"x"}}`); len(issues) == 0 {
		t.Fatalf("expected >8 allowedHosts to be rejected")
	}
	if firstNonEmpty("", "hit") != "hit" || firstNonEmpty("  ", "fallback") != "fallback" {
		t.Fatalf("firstNonEmpty boundary check failed")
	}
	if _, err := RepairWidget(context.Background(), nil, ProviderConfig{BaseURL: "http://example.com/v1"}, "{}", []ValidationIssue{{Code: "X", MessageZh: "err"}}); err == nil {
		t.Fatalf("expected RepairWidget with insecure endpoint to fail")
	}
	if _, err := RepairWidget(context.Background(), nil, DefaultProviderConfig(), "   ", nil); err == nil {
		t.Fatalf("expected RepairWidget with empty spec to fail")
	}
	// ValidateEndpoint 覆盖畸形 URL / 非法 scheme
	if err := (ProviderConfig{BaseURL: "://invalid-url"}).ValidateEndpoint(); err == nil {
		t.Fatalf("expected malformed baseURL rejected")
	}
	if err := (ProviderConfig{BaseURL: "ftp://example.com/v1"}).ValidateEndpoint(); err == nil {
		t.Fatalf("expected ftp scheme rejected")
	}
	// Normalize 覆盖 Anthropic 默认值
	anth := (ProviderConfig{Provider: ProviderAnthropic}).Normalize()
	if anth.BaseURL == "" || anth.Model == "" {
		t.Fatalf("expected Anthropic Normalize defaults, got %+v", anth)
	}
	// NewStudioWorkspace 空目录回退与 ValidateSpec 多种非法输入分支
	if wsDefault := NewStudioWorkspace(""); wsDefault.Dir == "" {
		t.Fatalf("expected non-empty default workspace dir")
	}
	for _, badSpec := range []string{
		"",
		"[]",
		`{"schemaVersion":2,"id":"ok-id","name":"n","layout":{"type":"text","text":"x"}}`,
		`{"schemaVersion":1,"id":"!","name":"n","layout":{"type":"text","text":"x"}}`,
		`{"schemaVersion":1,"id":"ok-id","name":"","layout":{"type":"text","text":"x"}}`,
		`{"schemaVersion":1,"id":"ok-id","name":"n","command":"calc","layout":{"type":"text","text":"x"}}`,
		`{"schemaVersion":1,"id":"ok-id","name":"n","actions":{"a":{"op":"invalid","key":"k"}},"layout":{"type":"text","text":"x"}}`,
		`{"schemaVersion":1,"id":"ok-id","name":"n","layouts":"not-object"}`,
		`{"schemaVersion":1,"id":"ok-id","name":"n"}`,
	} {
		if _, issues := ValidateSpec(badSpec); len(issues) == 0 {
			t.Fatalf("expected ValidateSpec to reject %s", badSpec)
		}
	}
	// GenerateWidget 空提示词与非法端点拦截
	if _, err := GenerateWidget(context.Background(), nil, DefaultProviderConfig(), "   ", ""); err == nil {
		t.Fatalf("expected empty prompt to fail GenerateWidget")
	}
	if _, err := GenerateWidget(context.Background(), nil, ProviderConfig{BaseURL: "http://example.com/v1"}, "make clock", ""); err == nil {
		t.Fatalf("expected insecure endpoint to fail GenerateWidget")
	}
}
