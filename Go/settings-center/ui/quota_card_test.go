package ui

import (
	"image/png"
	"os"
	"path/filepath"
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestSavedRelayTriggerCanChangeWithoutCredentials(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.State["aiQuota"] = map[string]any{
		"catalog":  []any{map[string]any{"id": "sub2api", "name": "Sub2API 中转站", "mode": "relay"}},
		"profiles": []any{map[string]any{"id": "relay", "name": "工作中转站（日常 Codex 与 Claude 开发环境）", "provider": "sub2api", "agent": "codex"}},
	}
	a.quotaSources.open = true
	var kind string
	var params map[string]any
	a.onCommand = func(name string, data any) { kind, params = name, data.(map[string]any) }
	visual := ui.NewTester(a.View, WindowW60, WindowH60)
	if err := visual.Click("修改检测方式 工作中转站（日常 Codex 与 Claude 开发环境）"); err != nil {
		t.Fatal(err)
	}
	visual.Frame()
	if a.quotaSources.trigger != "codex" {
		t.Fatal("existing binding was not loaded")
	}
	if _, ok := visual.Find("额度 API 密钥"); ok {
		t.Fatal("editing a trigger must not expose credentials")
	}
	if err := visual.Click("上岛触发：不上岛"); err != nil {
		t.Fatal(err)
	}
	visual.Frame()
	if err := visual.Click("保存上岛触发方式"); err != nil {
		t.Fatal(err)
	}
	if kind != "aiQuotaSourceTrigger" || params["id"] != "relay" || params["agent"] != nil || len(params) != 2 {
		t.Fatalf("wrong trigger command: %s %+v", kind, params)
	}
}

func TestQuotaSourcesDialogFlows(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.State["pendingPage"] = ""
	a.State["aiQuota"] = map[string]any{
		"nativeSources": true,
		"settings":      map[string]any{"enabled": true, "fiveHour": float64(20), "weekly": float64(10)},
		"readings": []any{
			map[string]any{"id": "fixture-commandcode", "name": "Command Code", "status": "已连接", "fiveHour": float64(24), "weekly": float64(61)},
			map[string]any{"id": "fixture-dsh", "name": "DeepSeek Harness", "status": "已连接", "metrics": []any{map[string]any{"label": "账户余额", "value": "¥8.42"}}},
		},
		"catalog": []any{
			map[string]any{"id": "codex", "name": "Codex", "mode": "local"},
			map[string]any{"id": "commandcode", "name": "Command Code", "mode": "profile"},
			map[string]any{"id": "kimi-platform", "name": "Kimi 开放平台", "mode": "key"},
			map[string]any{"id": "dsh", "name": "DeepSeek Harness", "mode": "profile"},
			map[string]any{"id": "newapi", "name": "New API 中转站", "mode": "relay"},
			map[string]any{"id": "custom", "name": "自定义 JavaScript", "mode": "custom"},
			map[string]any{"id": "doubao", "name": "豆包", "mode": "browser"},
		},
	}
	a.quotaSources.open = true
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	save := func(name string) {
		dest := os.Getenv("DOTISLE_QUOTA_TEST_CAPTURE")
		if dest == "" {
			return
		}
		if err := os.MkdirAll(dest, 0700); err != nil {
			t.Fatal(err)
		}
		f, err := os.Create(filepath.Join(dest, name+".png"))
		if err != nil {
			t.Fatal(err)
		}
		defer f.Close()
		if err := png.Encode(f, tt.Image()); err != nil {
			t.Fatal(err)
		}
	}
	save("quota-source-dialog")
	if err := tt.Click("配置 New API 中转站"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if a.quotaSources.selected != "newapi" || a.quotaSources.mode != "relay" {
		t.Fatal("relay configuration did not open")
	}
	if _, ok := tt.Find("额度 API 密钥"); !ok {
		t.Fatal("missing protected credential input")
	}
	if err := tt.Click("上岛触发：DeepSeek Harness"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if a.quotaSources.trigger != "dsh" {
		t.Fatal("DeepSeek Harness relay trigger not selected")
	}
	save("quota-relay-setup")
	if err := tt.Click("返回来源列表"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if err := tt.Click("配置 Command Code"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if _, ok := tt.Find("额度 API 密钥"); ok || a.quotaSources.mode != "profile" {
		t.Fatal("on-device accounts must not ask for an API key")
	}
	if err := tt.Click("返回来源列表"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if err := tt.Click("配置 Kimi 开放平台"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if _, ok := tt.Find("额度 API 密钥"); !ok || a.quotaSources.mode != "key" {
		t.Fatal("manual accounts must ask for an API key")
	}
	if err := tt.Click("返回来源列表"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if err := tt.Click("配置 豆包"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if _, ok := tt.Find("额度 API 密钥"); ok || a.quotaSources.mode != "browser" {
		t.Fatal("Doubao uses official sign-in, not an API key")
	}
	if _, ok := tt.Find("添加此额度来源"); !ok {
		t.Fatal("missing browser authorization action")
	}
	save("quota-doubao-setup")
	if err := tt.Click("返回来源列表"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if err := tt.Click("配置 自定义 JavaScript"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if _, ok := tt.Find("自定义额度脚本"); !ok {
		t.Fatal("missing script input")
	}
	if _, ok := tt.Find("保存并运行额度脚本"); !ok {
		t.Fatal("missing explicit script execution action")
	}
	save("quota-custom-setup")
}

func TestQuotaRemainingDoesNotConflateUnknownAndZero(t *testing.T) {
	for _, tc := range []struct {
		name  string
		value any
		count int
	}{
		{"已耗尽", float64(0), 1},
		{"未知", nil, 0},
		{"无效", float64(-1), 0},
	} {
		t.Run(tc.name, func(t *testing.T) {
			lines := quotaLines60(map[string]any{"fiveHour": tc.value}, nil)
			if len(lines) != tc.count || len(lines) > 0 && lines[0].percent != 0 {
				t.Fatalf("未知额度与已耗尽额度混淆：%+v", lines)
			}
		})
	}
}

func TestQuotaTokenMetricsPreserveZeroAndUnknown(t *testing.T) {
	for _, tc := range []struct {
		name                      string
		remaining, total, percent float64
		count                     int
	}{
		{"已耗尽", 0, 2000000, 0, 1},
		{"仍有额度", 500000, 2000000, 25, 1},
		{"总量未知", 0, 0, -1, 2},
	} {
		t.Run(tc.name, func(t *testing.T) {
			row := map[string]any{
				"fiveHour": float64(40),
				"metrics": []any{map[string]any{
					"label": "TOKEN", "value": "原始读数",
					"tokenQuota": map[string]any{"remaining": tc.remaining, "total": tc.total},
				}},
			}
			lines := quotaLines60(row, nil)
			if len(lines) != tc.count || lines[0].percent != tc.percent || lines[0].value != "原始读数" {
				t.Fatalf("TOKEN 读数未保留：%+v", lines)
			}
			if tc.count == 2 && lines[1].percent != 40 {
				t.Fatalf("未知 TOKEN 总量未保留时间窗读数：%+v", lines)
			}
		})
	}
}
