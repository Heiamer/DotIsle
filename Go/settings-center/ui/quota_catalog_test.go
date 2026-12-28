package ui

import (
	"errors"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

func fullCapabilityCatalogFixture() []any {
	return []any{
		map[string]any{
			"id": "codex", "name": "Codex", "mode": "local", "suggestedAgent": "codex",
			"authKind": "none", "requiresDpapi": false, "supportsLocalToggle": true,
			"localSettingKey": "codex", "samplerImplemented": true,
		},
		map[string]any{
			"id": "claude", "name": "Claude", "mode": "local", "suggestedAgent": "claude",
			"authKind": "none", "requiresDpapi": false, "supportsLocalToggle": true,
			"localSettingKey": "claude", "samplerImplemented": true,
		},
		map[string]any{
			"id": "antigravity", "name": "Antigravity", "mode": "local", "suggestedAgent": "antigravity",
			"authKind": "none", "requiresDpapi": false, "supportsLocalToggle": true,
			"localSettingKey": "antigravity", "samplerImplemented": true,
		},
		map[string]any{
			"id": "cursor", "name": "Cursor", "mode": "local", "suggestedAgent": "cursor",
			"authKind": "none", "requiresDpapi": false, "supportsLocalToggle": true,
			"localSettingKey": "cursor", "samplerImplemented": true,
		},
		map[string]any{
			"id": "commandcode", "name": "Command Code", "mode": "profile",
			"authKind": "none", "requiresDpapi": false, "supportsLocalToggle": false,
			"localSettingKey": "", "samplerImplemented": false,
		},
		map[string]any{
			"id": "deepseek", "name": "DeepSeek", "mode": "key",
			"authKind": "token", "requiresDpapi": true, "supportsLocalToggle": false,
			"localSettingKey": "", "samplerImplemented": true,
		},
		map[string]any{
			"id": "newapi", "name": "New API 中转站", "mode": "relay",
			"authKind": "token", "requiresDpapi": true, "supportsLocalToggle": false,
			"localSettingKey": "", "samplerImplemented": true,
		},
	}
}

func TestQuotaCatalogCapabilityParsingAndLegacyFallback(t *testing.T) {
	// 1. 新版 C++ 能力字段完整解析
	cursorCap := parseQuotaProviderCap(map[string]any{
		"id": "cursor", "name": "Cursor", "mode": "local", "suggestedAgent": "cursor",
		"authKind": "none", "requiresDpapi": false, "supportsLocalToggle": true,
		"localSettingKey": "cursor", "samplerImplemented": true,
	})
	if !cursorCap.SupportsLocalToggle || cursorCap.LocalSettingKey != "cursor" || cursorCap.RequiresDpapi || !cursorCap.SamplerImplemented || cursorCap.AuthKind != "none" {
		t.Fatalf("unexpected cursor capability: %+v", cursorCap)
	}

	unimplCap := parseQuotaProviderCap(map[string]any{
		"id": "commandcode", "name": "Command Code", "mode": "profile",
		"authKind": "none", "requiresDpapi": false, "supportsLocalToggle": false,
		"localSettingKey": "", "samplerImplemented": false,
	})
	if unimplCap.SamplerImplemented || unimplCap.SupportsLocalToggle || unimplCap.RequiresDpapi {
		t.Fatalf("unimplemented profile must not claim implemented: %+v", unimplCap)
	}

	// 2. 旧版 island-core 缺新字段时的安全向后兼容回退
	legacyProfile := parseQuotaProviderCap(map[string]any{"id": "commandcode", "name": "Command Code", "mode": "profile"})
	if legacyProfile.AuthKind != "none" || legacyProfile.RequiresDpapi || legacyProfile.SupportsLocalToggle || !legacyProfile.SamplerImplemented {
		t.Fatalf("unexpected legacy profile fallback: %+v", legacyProfile)
	}
	legacyKey := parseQuotaProviderCap(map[string]any{"id": "deepseek", "name": "DeepSeek", "mode": "key"})
	if legacyKey.AuthKind != "token" || !legacyKey.RequiresDpapi || legacyKey.SupportsLocalToggle || !legacyKey.SamplerImplemented {
		t.Fatalf("unexpected legacy key fallback: %+v", legacyKey)
	}
	legacyLocal := parseQuotaProviderCap(map[string]any{"id": "codex", "name": "Codex", "mode": "local"})
	if !legacyLocal.SupportsLocalToggle || legacyLocal.LocalSettingKey != "codex" || legacyLocal.RequiresDpapi {
		t.Fatalf("unexpected legacy local fallback: %+v", legacyLocal)
	}
	legacyBrowser := parseQuotaProviderCap(map[string]any{"id": "doubao", "name": "豆包", "mode": "browser"})
	if legacyBrowser.AuthKind != "browser" || !legacyBrowser.RequiresDpapi || !legacyBrowser.SamplerImplemented {
		t.Fatalf("unexpected legacy browser fallback: %+v", legacyBrowser)
	}
	legacyCustom := parseQuotaProviderCap(map[string]any{"id": "custom", "name": "自定义 JavaScript", "mode": "custom"})
	if legacyCustom.AuthKind != "script" || !legacyCustom.RequiresDpapi || !legacyCustom.SamplerImplemented {
		t.Fatalf("unexpected legacy custom fallback: %+v", legacyCustom)
	}

	// 3. quotaIslandSettingKey60 默认表必须包含 cursor 且返回真实配置键
	if key, ok := quotaIslandSettingKey60("cursor"); !ok || key != "cursor" {
		t.Fatalf("quotaIslandSettingKey60(cursor) = (%q, %v), want (\"cursor\", true)", key, ok)
	}
}

func TestQuota60CursorToggleDispatchesConfigure(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Connected = true
	a.Shell60 = true
	a.State["pendingPage"] = ""
	a.Page = PageQuota60
	settings := map[string]any{"enabled": true, "cursor": false}
	a.State["aiQuota"] = map[string]any{
		"nativeSources": true,
		"settings":      settings,
		"catalog":       fullCapabilityCatalogFixture(),
		"readings":      []any{},
	}

	var gotCmd string
	var gotPayload map[string]any
	a.onCommand = func(name string, value any) {
		gotCmd = name
		gotPayload, _ = value.(map[string]any)
	}

	t60 := theme60(&a.Palette)
	tt := ui.NewTester(func() {
		a.quotaAgents60(&t60, 20, 20, 320, a.State["aiQuota"].(map[string]any), settings, nil)
	}, 360, 340)
	tt.Frame()
	if !tt.HasText("Cursor") {
		t.Fatalf("Cursor agent row not rendered: %v", tt.Texts())
	}
	// 第 4 行（index=3）为 Cursor，开关中心位于 x = 20 + 320 - 60 + 20 = 300, y = 20 + 64 + 3*52 + 12 + 12 = 264
	tt.ClickAt(ui.Point{X: 300, Y: 264})
	tt.Frame()
	if gotCmd != "aiQuotaConfigure" || gotPayload["cursor"] != true || gotPayload["enabled"] != true {
		t.Fatalf("cursor toggle failed: cmd=%q payload=%+v toast=%q", gotCmd, gotPayload, a.toast)
	}
	if a.toast != "" {
		t.Fatalf("cursor toggle must not show redirect toast, got %q", a.toast)
	}
}

func TestQuotaPluginRowCursorToggleDispatchesConfigure(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Connected = true
	settings := map[string]any{"enabled": true}
	a.State["aiQuota"] = map[string]any{
		"nativeSources": true,
		"settings":      settings,
		"catalog":       fullCapabilityCatalogFixture(),
	}
	var toggled []string
	a.onCommand = func(command string, value any) {
		values := value.(map[string]any)
		if command != "aiQuotaConfigure" {
			t.Fatalf("unexpected command %q", command)
		}
		for _, key := range []string{"cursor", "codex", "claude", "antigravity", "codexQuestions"} {
			if v, ok := values[key].(bool); ok {
				toggled = append(toggled, key)
				settings[key] = v
			}
		}
	}

	tt := ui.NewTester(func() { a.quotaPluginRow(20, 20, 470) }, 510, 680)
	tt.Frame()
	if err := tt.Click("Cursor 本机额度"); err != nil {
		t.Fatalf("Cursor 本机额度 button missing: %v", err)
	}
	tt.Frame()
	if !slices.Equal(toggled, []string{"cursor"}) || settings["cursor"] != true {
		t.Fatalf("Cursor toggle did not dispatch aiQuotaConfigure: toggled=%v settings=%+v", toggled, settings)
	}
}

func TestQuotaSourcesCapabilityDrivenRenderingAndGuards(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Connected = true
	a.State["aiQuota"] = map[string]any{
		"nativeSources": true,
		"settings":      map[string]any{"enabled": true},
		"catalog":       fullCapabilityCatalogFixture(),
		"profiles":      []any{},
	}
	a.quotaSources.open = true

	called := false
	a.onAsyncRequest = func(name string, value any) (map[string]any, error) {
		called = true
		return map[string]any{"success": true}, nil
	}

	tt := ui.NewTester(a.View, 1200, 800)
	tt.Frame()

	// 1. Cursor 标为本机检测，Command Code 标为待原生转译，均不可通过“配置”按钮添加
	if _, ok := tt.Find("配置 Cursor"); ok {
		t.Fatal("local provider cursor must not expose add-source button")
	}
	if _, ok := tt.Find("配置 Command Code"); ok {
		t.Fatal("unimplemented profile commandcode must not expose add-source button")
	}
	if !tt.HasText("内置本机读取") || !tt.HasText("待原生转译") {
		t.Fatalf("expected capability badges in dialog: %v", tt.Texts())
	}

	// 2. 已实现且 requiresDpapi == true 的 DeepSeek 必须显示密钥输入框，且空密钥拦截不发送 IPC
	if err := tt.Click("配置 DeepSeek"); err != nil {
		t.Fatalf("DeepSeek configure button missing: %v", err)
	}
	tt.Frame()
	if _, ok := tt.Find("额度 API 密钥"); !ok {
		t.Fatal("DeepSeek must show DPAPI secret input")
	}
	a.quotaSources.secret = "   "
	a.addQuotaSource()
	if called || a.quotaSources.status != "请填写额度 API 密钥。" {
		t.Fatalf("empty secret must be blocked: called=%v status=%q", called, a.quotaSources.status)
	}

	// 3. 直接尝试提交未实现或本机开关来源也必须被拦截
	a.quotaSources = quotaSourcePanel{
		open: true, selected: "commandcode", mode: "profile",
		authKind: "none", requiresDpapi: false, supportsLocalToggle: false, samplerImplemented: false,
	}
	a.addQuotaSource()
	if called || a.quotaSources.status != "该来源暂未完成原生转译，暂不支持添加。" {
		t.Fatalf("unimplemented provider must be blocked: called=%v status=%q", called, a.quotaSources.status)
	}

	a.quotaSources = quotaSourcePanel{
		open: true, selected: "cursor", mode: "local",
		authKind: "none", requiresDpapi: false, supportsLocalToggle: true, samplerImplemented: true,
	}
	a.addQuotaSource()
	if called || a.quotaSources.status != "该来源为内置本机检测，请直接开启本机开关。" {
		t.Fatalf("local toggle provider must be blocked: called=%v status=%q", called, a.quotaSources.status)
	}
}

func TestQuotaSourceAddAppliesCommandReplyImmediately(t *testing.T) {
	a := newTestApp(t)
	a.Connected = true
	a.State["aiQuota"] = map[string]any{
		"nativeSources": true,
		"settings":      map[string]any{"enabled": true},
		"catalog":       fullCapabilityCatalogFixture(),
		"profiles":      []any{},
	}

	var uiMu sync.Mutex
	a.onApplyAsync = func(fn func()) {
		uiMu.Lock()
		defer uiMu.Unlock()
		fn()
	}

	waitAsync := func(label string) {
		t.Helper()
		deadline := time.Now().Add(3 * time.Second)
		for a.asyncRequests.Load() != 0 {
			if time.Now().After(deadline) {
				t.Fatalf("%s: timed out waiting for asyncRequests to reach 0", label)
			}
			time.Sleep(5 * time.Millisecond)
		}
	}

	// 1. 成功路径：先写 DPAPI 凭据文件，不发送明文密钥，且 applyCommandReply 立即刷新 a.State["aiQuota"]
	var dpapiExistedAtIPC bool
	var capturedReq map[string]any
	a.onAsyncRequest = func(name string, value any) (map[string]any, error) {
		if name != "aiQuotaSourceAdd" {
			t.Errorf("unexpected async request %q", name)
		}
		req, _ := value.(map[string]any)
		capturedReq = req
		id := stateString(req, "", "id")
		if _, err := os.Stat(filepath.Join(a.Data, "ai-quota", id+".dpapi")); err == nil {
			dpapiExistedAtIPC = true
		}
		return map[string]any{
			"success": true,
			"message": "已添加额度来源",
			"aiQuota": map[string]any{
				"nativeSources": true,
				"settings":      map[string]any{"enabled": true},
				"catalog":       fullCapabilityCatalogFixture(),
				"profiles": []any{
					map[string]any{"id": id, "provider": "deepseek", "name": "My DeepSeek", "site": ""},
				},
			},
		}, nil
	}

	a.quotaSources = quotaSourcePanel{
		open:               true,
		selected:           "deepseek",
		mode:               "key",
		title:              "DeepSeek",
		name:               "My DeepSeek",
		secret:             "sk-test-secret-value-1234",
		authKind:           "token",
		requiresDpapi:      true,
		samplerImplemented: true,
	}
	a.addQuotaSource()
	waitAsync("success addQuotaSource")

	uiMu.Lock()
	busyAfterSuccess := a.quotaSources.busy
	updated, _ := a.State["aiQuota"].(map[string]any)
	profiles, _ := updated["profiles"].([]any)
	uiMu.Unlock()

	if busyAfterSuccess {
		t.Fatal("quotaSources remained busy after reply")
	}
	if !dpapiExistedAtIPC {
		t.Fatal("DPAPI credential file must be written before sending aiQuotaSourceAdd")
	}
	if _, leaked := capturedReq["token"]; leaked {
		t.Fatal("plaintext token must never be sent over Named Pipe IPC")
	}
	if _, leaked := capturedReq["secret"]; leaked {
		t.Fatal("plaintext secret must never be sent over Named Pipe IPC")
	}
	if len(profiles) != 1 {
		t.Fatalf("applyCommandReply did not immediately refresh a.State[aiQuota].profiles: %+v", updated)
	}

	// 2. 失败路径：后端拒绝时删除残留 DPAPI 文件并通过 applyCommandReply 展示失败提示
	var failedID string
	a.onAsyncRequest = func(name string, value any) (map[string]any, error) {
		req, _ := value.(map[string]any)
		failedID = stateString(req, "", "id")
		return map[string]any{"success": false, "message": "来源被拒绝"}, nil
	}
	a.quotaSources = quotaSourcePanel{
		open:               true,
		selected:           "deepseek",
		mode:               "key",
		title:              "DeepSeek",
		name:               "Rejected Key",
		secret:             "sk-test-reject-5678",
		authKind:           "token",
		requiresDpapi:      true,
		samplerImplemented: true,
	}
	a.addQuotaSource()
	waitAsync("failed addQuotaSource")

	uiMu.Lock()
	failToast := a.toast
	failStatus := a.quotaSources.status
	uiMu.Unlock()
	if failedID == "" {
		t.Fatal("expected aiQuotaSourceAdd to be invoked")
	}
	if _, err := os.Stat(filepath.Join(a.Data, "ai-quota", failedID+".dpapi")); !os.IsNotExist(err) {
		t.Fatalf("DPAPI file must be removed when aiQuotaSourceAdd fails: %v", err)
	}
	if !strings.Contains(failToast, "来源被拒绝") || failStatus != "来源被拒绝" {
		t.Fatalf("expected failure toast and status from applyCommandReply, got toast=%q status=%q", failToast, failStatus)
	}
}

func TestQuotaSourceAddIpcErrorRemovesDpapiCredential(t *testing.T) {
	a := newTestApp(t)
	a.Connected = true
	a.State["aiQuota"] = map[string]any{
		"nativeSources": true,
		"settings":      map[string]any{"enabled": true},
		"catalog":       fullCapabilityCatalogFixture(),
		"profiles":      []any{},
	}

	var uiMu sync.Mutex
	a.onApplyAsync = func(fn func()) {
		uiMu.Lock()
		defer uiMu.Unlock()
		fn()
	}
	waitAsync := func(label string) {
		t.Helper()
		deadline := time.Now().Add(3 * time.Second)
		for a.asyncRequests.Load() != 0 {
			if time.Now().After(deadline) {
				t.Fatalf("%s: timed out waiting for asyncRequests to reach 0", label)
			}
			time.Sleep(5 * time.Millisecond)
		}
	}

	var brokenID string
	a.onAsyncRequest = func(name string, value any) (map[string]any, error) {
		req, _ := value.(map[string]any)
		brokenID = stateString(req, "", "id")
		return nil, errors.New("pipe disconnected")
	}
	a.quotaSources = quotaSourcePanel{
		open:               true,
		selected:           "deepseek",
		mode:               "key",
		title:              "DeepSeek",
		name:               "Broken Key",
		secret:             "sk-test-broken-9999",
		authKind:           "token",
		requiresDpapi:      true,
		samplerImplemented: true,
	}
	a.addQuotaSource()
	waitAsync("ipc-error addQuotaSource")

	if brokenID == "" {
		t.Fatal("expected aiQuotaSourceAdd to be invoked")
	}
	if _, err := os.Stat(filepath.Join(a.Data, "ai-quota", brokenID+".dpapi")); !os.IsNotExist(err) {
		t.Fatalf("DPAPI credential must be removed when the pipe call errors out: %v", err)
	}
	uiMu.Lock()
	status := a.quotaSources.status
	uiMu.Unlock()
	if !strings.Contains(status, "没有收到保存确认") {
		t.Fatalf("expected ipc-error status, got %q", status)
	}
}

func TestQuotaSourcesDialogGatesUnimplementedSourceForms(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Connected = true
	a.State["aiQuota"] = map[string]any{
		"nativeSources": true,
		"settings":      map[string]any{"enabled": true},
		"catalog": []any{
			map[string]any{
				"id": "doubao", "name": "豆包", "mode": "browser",
				"authKind": "browser", "requiresDpapi": true, "supportsLocalToggle": false,
				"localSettingKey": "", "samplerImplemented": false,
			},
		},
		"profiles": []any{},
	}
	// 模拟旧入口直接预选未实现来源：防御性门禁必须渲染提示而非表单。
	a.quotaSources = quotaSourcePanel{
		open: true, selected: "doubao", mode: "browser", title: "豆包",
		authKind: "browser", requiresDpapi: true,
		supportsLocalToggle: false, samplerImplemented: false,
	}
	tt := ui.NewTester(a.View, 1200, 800)
	tt.Frame()
	if !tt.HasText("该来源待原生转译，暂不支持添加。") {
		t.Fatalf("unimplemented source must show pending notice: %v", tt.Texts())
	}
	if _, ok := tt.Find("前往官网授权"); ok {
		t.Fatal("unimplemented browser source must not expose the dead authorize button")
	}
	if _, ok := tt.Find("额度 API 密钥"); ok {
		t.Fatal("unimplemented source must not render credential forms")
	}
}

func TestQuota20CatalogCardDoesNotPreselectUnimplementedSource(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageQuota60
	a.Connected = true
	a.State["pendingPage"] = ""
	a.State["aiQuota"] = map[string]any{
		"nativeSources": true,
		"settings":      map[string]any{"enabled": true},
		"catalog": []any{
			map[string]any{
				"id": "doubao", "name": "豆包", "mode": "browser", "suggestedAgent": "",
				"authKind": "browser", "requiresDpapi": true, "supportsLocalToggle": false,
				"localSettingKey": "", "samplerImplemented": false,
			},
		},
		"profiles": []any{},
	}
	tt := ui.NewTester(a.View, 1200, 1400)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()
	// 点击进入二级「数据源与 Hook 接入」子页面
	if err := tt.Click("数据源与 Hook 接入"); err != nil {
		t.Fatalf("enter data sources subpage failed: %v", err)
	}
	tt.Frame()
	tt.Frame()
	if err := tt.Click("接入 豆包"); err != nil {
		t.Fatalf("doubao catalog card missing: %v", err)
	}
	tt.Frame()
	if a.quotaSources.selected != "" {
		t.Fatalf("unimplemented source must not be preselected into the form, got %q", a.quotaSources.selected)
	}
}

func TestQuotaLocalToggleMixedVersionFallback(t *testing.T) {
	// 旧内核 catalog 非空但缺能力字段：cursor 旧 mode=profile 不带 supportsLocalToggle，
	// 本机开关列表与设置键必须回退到默认本机能力，而不是静默消失。
	legacyState := map[string]any{
		"catalog": []any{
			map[string]any{"id": "codex", "name": "Codex", "mode": "local", "suggestedAgent": "codex"},
			map[string]any{"id": "cursor", "name": "Cursor", "mode": "profile"},
		},
	}
	toggles := quotaLocalToggleList(legacyState)
	if len(toggles) != 2 {
		t.Fatalf("legacy catalog with only codex and cursor must yield exactly 2 toggles, got %d: %+v", len(toggles), toggles)
	}
	found := map[string]bool{}
	for _, cap := range toggles {
		found[cap.ID] = true
	}
	if !found["codex"] || !found["cursor"] {
		t.Fatalf("mixed-version local toggle list lost cursor: %+v", toggles)
	}
	key, supported := quotaIslandSettingKeyFromState60(legacyState, "cursor")
	if !supported || key != "cursor" {
		t.Fatalf("mixed-version cursor setting key = (%q, %v), want (cursor, true)", key, supported)
	}

	// 新内核明确声明某来源不支持本机开关时，必须尊重目录而不是强行补齐。
	declinedState := map[string]any{
		"catalog": []any{
			map[string]any{
				"id": "codex", "name": "Codex", "mode": "local", "suggestedAgent": "codex",
				"authKind": "none", "requiresDpapi": false, "supportsLocalToggle": true,
				"localSettingKey": "codex", "samplerImplemented": true,
			},
			map[string]any{
				"id": "cursor", "name": "Cursor", "mode": "profile",
				"authKind": "none", "requiresDpapi": false, "supportsLocalToggle": false,
				"localSettingKey": "", "samplerImplemented": true,
			},
		},
	}
	for _, cap := range quotaLocalToggleList(declinedState) {
		if cap.ID == "cursor" {
			t.Fatal("catalog-declined cursor must stay out of the local toggle list")
		}
	}
	if got := quotaLocalToggleList(declinedState); len(got) != 1 || got[0].ID != "codex" {
		t.Fatalf("explicit supportsLocalToggle=false must not be backfilled, got %+v", got)
	}
	if key, supported := quotaIslandSettingKeyFromState60(declinedState, "cursor"); supported || key != "" {
		t.Fatalf("catalog-declined cursor key = (%q, %v), want empty unsupported", key, supported)
	}
	// 显式 false 即使出现在 mode=local 且缺 localSettingKey 的条目上，也不得补齐设置键。
	explicitFalseLocal := map[string]any{
		"catalog": []any{
			map[string]any{"id": "cursor", "name": "Cursor", "mode": "local", "supportsLocalToggle": false},
		},
	}
	if key, supported := quotaIslandSettingKeyFromState60(explicitFalseLocal, "cursor"); supported || key != "" {
		t.Fatalf("explicit false on local-mode cursor must not fall back to setting key, got (%q, %v)", key, supported)
	}

	// 字段值为 null（Go nil）或非 bool 时按缺字段处理：本机来源可补齐，目录未列出的来源仍不复活。
	nullOrNonBoolState := map[string]any{
		"catalog": []any{
			map[string]any{"id": "codex", "name": "Codex", "mode": "local", "supportsLocalToggle": true, "localSettingKey": "codex"},
			map[string]any{"id": "cursor", "name": "Cursor", "mode": "profile", "supportsLocalToggle": nil},
			map[string]any{"id": "antigravity", "name": "Antigravity", "mode": "profile", "supportsLocalToggle": "yes"},
		},
	}
	nullToggles := quotaLocalToggleList(nullOrNonBoolState)
	if len(nullToggles) != 3 {
		t.Fatalf("null/non-bool supportsLocalToggle on local legacy entries should backfill without resurrecting absent defaults, got %+v", nullToggles)
	}
	nullFound := map[string]bool{}
	for _, cap := range nullToggles {
		nullFound[cap.ID] = true
	}
	if !nullFound["codex"] || !nullFound["cursor"] || !nullFound["antigravity"] || nullFound["claude"] {
		t.Fatalf("unexpected backfill set for null/non-bool fields: %+v", nullToggles)
	}
	if key, supported := quotaIslandSettingKeyFromState60(nullOrNonBoolState, "cursor"); !supported || key != "cursor" {
		t.Fatalf("null supportsLocalToggle cursor key = (%q, %v), want (cursor, true)", key, supported)
	}

	// 新内核目录若只声明非本机来源，必须尊重为空列表，不得回退成 4 个默认本机开关。
	nonLocalState := map[string]any{
		"catalog": []any{
			map[string]any{
				"id": "deepseek", "name": "DeepSeek", "mode": "key",
				"authKind": "token", "requiresDpapi": true, "supportsLocalToggle": false,
				"localSettingKey": "", "samplerImplemented": true,
			},
		},
	}
	if toggles := quotaLocalToggleList(nonLocalState); len(toggles) != 0 {
		t.Fatalf("catalog with no local providers must not resurrect defaults: %+v", toggles)
	}

	// 新内核目录未列出的本机来源也不能被补回来。
	codexOnlyState := map[string]any{
		"catalog": []any{
			map[string]any{
				"id": "codex", "name": "Codex", "mode": "local", "suggestedAgent": "codex",
				"authKind": "none", "requiresDpapi": false, "supportsLocalToggle": true,
				"localSettingKey": "codex", "samplerImplemented": true,
			},
		},
	}
	only := quotaLocalToggleList(codexOnlyState)
	if len(only) != 1 || only[0].ID != "codex" {
		t.Fatalf("absent local providers must not be resurrected: %+v", only)
	}

	// 旧内核目录若只含非本机来源，也不得回退成 4 个默认本机开关。
	legacyNonLocal := map[string]any{
		"catalog": []any{
			map[string]any{"id": "deepseek", "name": "DeepSeek", "mode": "key"},
		},
	}
	if toggles := quotaLocalToggleList(legacyNonLocal); len(toggles) != 0 {
		t.Fatalf("legacy catalog with no local providers must stay empty: %+v", toggles)
	}
}
