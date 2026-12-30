package widgetstudio

import (
	"context"
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"net/url"
	"os"
	"path/filepath"
	"runtime"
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
	// 合法公网 HTTPS 与显式本机回环 HTTP（Ollama/LM Studio）应放行
	for _, okURL := range []string{
		"http://127.0.0.1:11434/v1",
		"http://localhost:11434/v1",
		"http://[::1]:11434/v1",
		"https://api.openai.com/v1",
		"https://api.anthropic.com",
		"https://api.deepseek.com/v1",
	} {
		if err := (ProviderConfig{BaseURL: okURL}).ValidateEndpoint(); err != nil {
			t.Fatalf("expected endpoint %s to be allowed: %v", okURL, err)
		}
	}

	// 非本机 HTTP、私网/回环/云元数据/IPv4-mapped IPv6 HTTPS、含 userinfo/query/fragment 均必须拒绝
	for _, badURL := range []string{
		"http://example.com/v1",
		"http://10.0.0.1:11434/v1",
		"http://192.168.1.10:11434/v1",
		"https://169.254.169.254/latest/meta-data",
		"https://10.0.0.1/v1",
		"https://172.16.0.5/v1",
		"https://192.168.1.1/v1",
		"https://127.0.0.1:8443/v1",
		"https://[::1]:8443/v1",
		"https://[::ffff:127.0.0.1]/v1",
		"https://[fc00::1]/v1",
		"https://[fe80::1]/v1",
		"https://0.0.0.0/v1",
		"https://localhost/v1",
		"https://internal.local/v1",
		"https://0x7f000001/v1",
		"https://2130706433/v1",
		"https://user:pass@api.openai.com/v1",
		"https://api.openai.com/v1?foo=bar",
		"https://api.openai.com/v1#frag",
		"ftp://api.openai.com/v1",
	} {
		if err := (ProviderConfig{Provider: ProviderAnthropic, BaseURL: badURL}).ValidateEndpoint(); err == nil {
			t.Fatalf("expected %s to be rejected", badURL)
		}
	}
}

func TestGenerateWidgetBlocksCrossHostRedirectAndProtectsAPIKey(t *testing.T) {
	var targetHits atomic.Int32
	var leakedKey atomic.Value

	targetSrv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		targetHits.Add(1)
		if key := r.Header.Get("x-api-key"); key != "" {
			leakedKey.Store(key)
		}
		w.WriteHeader(http.StatusOK)
		_, _ = w.Write([]byte(`{"content":[{"type":"text","text":"should-not-be-reached"}]}`))
	}))
	defer targetSrv.Close()

	targetURL, err := url.Parse(targetSrv.URL)
	if err != nil {
		t.Fatalf("parse target url: %v", err)
	}
	redirectLocation := fmt.Sprintf("http://localhost:%s/internal-probe", targetURL.Port())

	relaySrv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Location", redirectLocation)
		w.WriteHeader(http.StatusTemporaryRedirect)
		_, _ = w.Write([]byte("INTERNAL_REDIRECT_BODY_SECRET"))
	}))
	defer relaySrv.Close()

	cfg := ProviderConfig{
		Provider: ProviderAnthropic,
		BaseURL:  relaySrv.URL,
		APIKey:   "sk-ant-do-not-leak-307",
		Model:    "claude-3-5-sonnet-latest",
	}
	// 传入 client=nil 验证生产默认客户端路径
	_, genErr := GenerateWidget(context.Background(), nil, cfg, "做一个倒计时组件", "")
	if genErr == nil {
		t.Fatalf("expected 307 redirect to be rejected")
	}
	if !strings.Contains(genErr.Error(), "不允许重定向") {
		t.Fatalf("expected redirect rejection message, got: %v", genErr)
	}
	if strings.Contains(genErr.Error(), "INTERNAL_REDIRECT_BODY_SECRET") {
		t.Fatalf("redirect response body must not be echoed in error: %v", genErr)
	}
	if targetHits.Load() != 0 {
		t.Fatalf("expected target server not to be hit, got %d hits", targetHits.Load())
	}
	if got := leakedKey.Load(); got != nil {
		t.Fatalf("expected x-api-key not to leak to redirect target, got %v", got)
	}
}

func TestValidateSpecNumericExpressionLimits(t *testing.T) {
	buildNestedAdd := func(depth int) string {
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
	makeSpecJSON := func(field, expr string) string {
		return fmt.Sprintf(`{"schemaVersion":1,"id":"expr-check","name":"表达式校验","layout":{"type":"ring",%q:%q}}`, field, expr)
	}

	// 16 层与带 {{ ... }} 空白包裹表达式应通过
	if _, issues := ValidateSpec(makeSpecJSON("value", "  {{ ratio(state.cups, settings.goal) }}  ")); len(issues) != 0 {
		t.Fatalf("expected wrapped ratio expr to pass, got %+v", issues)
	}
	if _, issues := ValidateSpec(makeSpecJSON("value", buildNestedAdd(16))); len(issues) != 0 {
		t.Fatalf("expected 16-depth expr to pass, got %+v", issues)
	}

	// 17 层、max 17 层、超长与 8500 层嵌套必须被拦截
	for _, tc := range []struct {
		name  string
		field string
		expr  string
	}{
		{"depth17-value", "value", buildNestedAdd(17)},
		{"depth17-max", "max", buildNestedAdd(17)},
		{"overlong", "value", "add(" + strings.Repeat("1", 260) + ",1)"},
		{"depth8500", "value", buildNestedAdd(8500)},
	} {
		_, issues := ValidateSpec(makeSpecJSON(tc.field, tc.expr))
		if len(issues) == 0 {
			t.Fatalf("expected %s to be rejected by ValidateSpec", tc.name)
		}
	}
}

func TestStudioWorkspacePersistence(t *testing.T) {
	ws := NewStudioWorkspace(t.TempDir())
	// 空 APIKey（如本地 Ollama）在所有平台均应正常保存与读取
	ollamaCfg := ProviderConfig{
		Provider: ProviderOpenAICompatible,
		BaseURL:  "http://127.0.0.1:11434/v1",
		Model:    "qwen2.5-coder:7b",
	}
	if err := ws.SaveProvider(ollamaCfg); err != nil {
		t.Fatalf("SaveProvider(ollama) failed: %v", err)
	}
	loadedCfg := ws.LoadProvider()
	if loadedCfg.BaseURL != ollamaCfg.BaseURL || loadedCfg.Model != ollamaCfg.Model || loadedCfg.APIKey != "" {
		t.Fatalf("provider mismatch: %+v", loadedCfg)
	}

	// 非空 APIKey：非 Windows 必须拒绝明文落盘；Windows 加密保存且磁盘不含明文
	secretKey := "sk-inert-plaintext-check-9f3a"
	keyCfg := ProviderConfig{
		Provider: ProviderOpenAICompatible,
		BaseURL:  "https://api.deepseek.com/v1",
		APIKey:   secretKey,
		Model:    "deepseek-chat",
	}
	saveErr := ws.SaveProvider(keyCfg)
	if runtime.GOOS != "windows" {
		if saveErr == nil {
			t.Fatalf("expected non-Windows SaveProvider with non-empty APIKey to fail")
		}
	} else {
		if saveErr != nil {
			t.Fatalf("expected Windows SaveProvider with DPAPI to succeed: %v", saveErr)
		}
		loadedKeyCfg := ws.LoadProvider()
		if loadedKeyCfg.APIKey != secretKey {
			t.Fatalf("expected Windows DPAPI roundtrip APIKey match")
		}
	}
	if rawProvider, err := os.ReadFile(filepath.Join(ws.Dir, "provider.json")); err == nil {
		if strings.Contains(string(rawProvider), secretKey) || strings.Contains(string(rawProvider), `"apiKey"`) {
			t.Fatalf("provider.json must never contain plaintext apiKey: %s", string(rawProvider))
		}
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

func TestStudioWorkspaceRejectsSymlinksAndCorruptCiphertext(t *testing.T) {
	baseDir := t.TempDir()
	decoyPath := filepath.Join(baseDir, "decoy.txt")
	const decoyOrig = "DECOY_UNTOUCHED_CONTENT"
	if err := os.WriteFile(decoyPath, []byte(decoyOrig), 0o600); err != nil {
		t.Fatalf("write decoy: %v", err)
	}

	ws := NewStudioWorkspace(filepath.Join(baseDir, "data"))
	if err := os.MkdirAll(ws.Dir, 0o700); err != nil {
		t.Fatalf("mkdir ws: %v", err)
	}

	// 1) 预置 provider.json.tmp 与 drafts.json.tmp 指向目录外诱饵文件时不得跟随覆写
	if err := os.Symlink(decoyPath, filepath.Join(ws.Dir, "provider.json.tmp")); err == nil {
		_ = os.Symlink(decoyPath, filepath.Join(ws.Dir, "drafts.json.tmp"))
		if err := ws.SaveProvider(ProviderConfig{BaseURL: "http://127.0.0.1:11434/v1", Model: "qwen2.5"}); err != nil {
			t.Fatalf("SaveProvider should ignore pre-planted .tmp symlink via random temp file: %v", err)
		}
		if _, err := ws.SaveDraft(DraftRecord{ID: "d1", Name: "草稿", SpecJSON: BuiltinTemplates()[0].SpecJSON}); err != nil {
			t.Fatalf("SaveDraft should ignore pre-planted .tmp symlink via random temp file: %v", err)
		}
		gotDecoy, _ := os.ReadFile(decoyPath)
		if string(gotDecoy) != decoyOrig {
			t.Fatalf("decoy file was overwritten via .tmp symlink!")
		}
	}

	// 2) 目标文件 provider.json 为符号链接时必须拒绝写入且不覆写诱饵文件
	ws2 := NewStudioWorkspace(filepath.Join(baseDir, "data2"))
	if err := os.MkdirAll(ws2.Dir, 0o700); err != nil {
		t.Fatalf("mkdir ws2: %v", err)
	}
	if err := os.Symlink(decoyPath, filepath.Join(ws2.Dir, "provider.json")); err == nil {
		if err := ws2.SaveProvider(ProviderConfig{BaseURL: "http://127.0.0.1:11434/v1", Model: "qwen2.5"}); err == nil {
			t.Fatalf("expected SaveProvider to reject symlinked provider.json")
		}
		gotDecoy, _ := os.ReadFile(decoyPath)
		if string(gotDecoy) != decoyOrig {
			t.Fatalf("decoy file was overwritten via target symlink!")
		}
	}

	// 3) 损坏 DPAPI 密文不得伪造凭据，且不得覆盖磁盘原文件
	ws3 := NewStudioWorkspace(filepath.Join(baseDir, "data3"))
	if err := os.MkdirAll(ws3.Dir, 0o700); err != nil {
		t.Fatalf("mkdir ws3: %v", err)
	}
	corruptRaw := `{"provider":"openai_compatible","baseUrl":"https://api.deepseek.com/v1","apiKeyDpapi":"!!!NOT_VALID_DPAPI!!!","model":"deepseek-chat"}`
	corruptPath := filepath.Join(ws3.Dir, "provider.json")
	if err := os.WriteFile(corruptPath, []byte(corruptRaw), 0o600); err != nil {
		t.Fatalf("write corrupt provider.json: %v", err)
	}
	loaded, err := ws3.LoadProviderWithError()
	if err == nil {
		t.Fatalf("expected error on corrupt DPAPI ciphertext")
	}
	if loaded.APIKey != "" {
		t.Fatalf("must not fabricate APIKey on corrupt ciphertext, got %q", loaded.APIKey)
	}
	if loaded.BaseURL != "https://api.deepseek.com/v1" || loaded.Model != "deepseek-chat" {
		t.Fatalf("expected non-sensitive fields preserved, got %+v", loaded)
	}
	afterRaw, _ := os.ReadFile(corruptPath)
	if string(afterRaw) != corruptRaw {
		t.Fatalf("corrupt provider.json must not be modified on failed load")
	}
}
