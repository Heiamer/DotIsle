package widgetstudio

import (
	"context"
	"encoding/json"
	"errors"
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

func TestSharedDeclarativeContractVectors(t *testing.T) {
	raw, err := os.ReadFile(filepath.Join("..", "..", "..", "tests", "declarative_widget_contract_vectors.json"))
	if err != nil {
		t.Fatalf("read shared vectors failed: %v", err)
	}
	var doc struct {
		Vectors []struct {
			Name       string `json:"name"`
			ExpectOk   bool   `json:"expectOk"`
			PrependBom bool   `json:"prependBom"`
			SpecJSON   string `json:"specJson"`
		} `json:"vectors"`
	}
	if err := json.Unmarshal(raw, &doc); err != nil {
		t.Fatalf("unmarshal shared vectors failed: %v", err)
	}
	if len(doc.Vectors) < 15 {
		t.Fatalf("expected >= 15 shared vectors, got %d", len(doc.Vectors))
	}
	for _, v := range doc.Vectors {
		spec := v.SpecJSON
		if v.PrependBom {
			spec = "\xef\xbb\xbf" + spec
		}
		_, issues := ValidateSpec(spec)
		gotOk := len(issues) == 0
		if gotOk != v.ExpectOk {
			t.Fatalf("vector %s mismatch: expectOk=%v gotOk=%v issues=%+v", v.Name, v.ExpectOk, gotOk, issues)
		}
	}
}

func TestCorruptDraftsReadOnlyProtectionAndQuarantineAndBOM(t *testing.T) {
	dir := t.TempDir()
	ws := NewStudioWorkspace(dir)
	studioDir := filepath.Join(dir, "WidgetStudio")
	if err := os.MkdirAll(studioDir, 0o755); err != nil {
		t.Fatalf("mkdir failed: %v", err)
	}

	// BOM-prefixed provider.json loads cleanly
	provPath := filepath.Join(studioDir, "provider.json")
	if err := os.WriteFile(provPath, append([]byte{0xEF, 0xBB, 0xBF}, []byte(`{"provider":"openai","baseUrl":"https://api.deepseek.com/v1","model":"deepseek-chat"}`)...), 0o600); err != nil {
		t.Fatalf("write BOM provider.json failed: %v", err)
	}
	if got := ws.LoadProvider(); got.Model != "deepseek-chat" {
		t.Fatalf("expected BOM provider.json to load, got %+v", got)
	}

	// Corrupt drafts.json enters read-only protection and refuses silent overwrite
	draftsPath := filepath.Join(studioDir, "drafts.json")
	corruptRaw := []byte("{not-valid-json-drafts")
	if err := os.WriteFile(draftsPath, corruptRaw, 0o600); err != nil {
		t.Fatalf("write corrupt drafts.json failed: %v", err)
	}
	_, status, loadErr := ws.LoadDraftsWithStatus()
	if loadErr == nil || status != DraftStatusCorrupt {
		t.Fatalf("expected DraftStatusCorrupt status with error, got status=%v err=%v", status, loadErr)
	}
	if _, err := ws.SaveDraft(DraftRecord{ID: "new-draft", Name: "新草稿", SpecJSON: BuiltinTemplates()[0].SpecJSON}); !errors.Is(err, ErrDraftsCorruptReadOnly) {
		t.Fatalf("expected ErrDraftsCorruptReadOnly on SaveDraft, got %v", err)
	}
	if _, err := ws.DeleteDraft("new-draft"); !errors.Is(err, ErrDraftsCorruptReadOnly) {
		t.Fatalf("expected ErrDraftsCorruptReadOnly on DeleteDraft, got %v", err)
	}
	// Verify corrupt file was untouched on disk
	stillRaw, err := os.ReadFile(draftsPath)
	if err != nil || string(stillRaw) != string(corruptRaw) {
		t.Fatalf("corrupt drafts.json must not be overwritten before quarantine")
	}

	// Quarantine moves corrupt file aside and unlocks writes
	backupPath, err := ws.QuarantineCorruptDrafts()
	if err != nil || backupPath == "" {
		t.Fatalf("QuarantineCorruptDrafts failed: path=%q err=%v", backupPath, err)
	}
	if _, err := os.Stat(backupPath); err != nil {
		t.Fatalf("expected quarantined backup file at %s: %v", backupPath, err)
	}
	saved, err := ws.SaveDraft(DraftRecord{ID: "recovered", Name: "恢复草稿", SpecJSON: BuiltinTemplates()[0].SpecJSON})
	if err != nil || len(saved) != 1 {
		t.Fatalf("SaveDraft after quarantine failed: err=%v len=%d", err, len(saved))
	}
}
