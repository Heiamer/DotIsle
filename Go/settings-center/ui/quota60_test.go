package ui

import (
	"math"
	"strings"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

func TestQuotaNeedsAuth60UsesTypedErrorKindOnly(t *testing.T) {
	cases := []struct {
		name string
		row  map[string]any
		want bool
	}{
		{
			name: "real 401/403 auth_error triggers reauth",
			row:  map[string]any{"errorKind": "auth_error", "status": "凭证已失效（HTTP 401），需重新授权"},
			want: true,
		},
		{
			name: "429 rate_limited with Chinese failure text must not trigger reauth",
			row:  map[string]any{"errorKind": "rate_limited", "status": "请求失败：触发限流（HTTP 429）"},
			want: false,
		},
		{
			name: "5xx server_error with Chinese error text must not trigger reauth",
			row:  map[string]any{"errorKind": "server_error", "status": "服务端错误（HTTP 503）"},
			want: false,
		},
		{
			name: "network_timeout with failure substring must not trigger reauth",
			row:  map[string]any{"errorKind": "network_timeout", "status": "网络连接失败或超时"},
			want: false,
		},
		{
			name: "parse_error must not trigger reauth",
			row:  map[string]any{"errorKind": "parse_error", "status": "解析错误"},
			want: false,
		},
		{
			name: "unsupported legacy provider must not trigger reauth",
			row:  map[string]any{"errorKind": "unsupported", "status": "暂不支持实时采集"},
			want: false,
		},
		{
			name: "missing errorKind even with Chinese failure status must not trigger reauth",
			row:  map[string]any{"status": "请求失败：上游错误"},
			want: false,
		},
		{
			name: "nil row is safe",
			row:  nil,
			want: false,
		},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			if got := quotaNeedsAuth60(tc.row); got != tc.want {
				t.Fatalf("quotaNeedsAuth60(%v) = %v, want %v", tc.row, got, tc.want)
			}
		})
	}
}

func TestQuotaErrorDisplay60DistinctMessages(t *testing.T) {
	cases := []struct {
		kind      string
		wantBadge string
		wantTone  string
	}{
		{"auth_error", "凭证失效", "critical"},
		{"rate_limited", "触发限流", "warning"},
		{"server_error", "服务异常", "warning"},
		{"network_timeout", "网络超时", "warning"},
		{"parse_error", "解析异常", "warning"},
		{"unsupported", "暂不支持", "muted"},
		{"", "", ""},
	}
	for _, tc := range cases {
		row := map[string]any{"errorKind": tc.kind}
		badge, detail, tone := quotaErrorDisplay60(row)
		if badge != tc.wantBadge || tone != tc.wantTone {
			t.Fatalf("kind=%q => (%q, %q, %q), want badge=%q tone=%q", tc.kind, badge, detail, tone, tc.wantBadge, tc.wantTone)
		}
		if tc.kind != "" && detail == "" {
			t.Fatalf("kind=%q returned empty detail", tc.kind)
		}
	}
}

func TestQuotaFreshnessAndStaleIndicatorsNeverFabricateTime(t *testing.T) {
	loc := time.FixedZone("CST", 8*3600)
	now := time.Date(2026, 12, 21, 14, 30, 0, 0, loc)
	sameDaySample := time.Date(2026, 12, 21, 13, 15, 42, 0, loc).Unix()
	prevDaySample := time.Date(2026, 12, 20, 22, 5, 0, 0, loc).Unix()

	// 正常实时读数：展示真实采样时间，不标陈旧
	freshRow := map[string]any{
		"sampledAt": float64(sameDaySample),
		"stale":     false,
	}
	if quotaIsStale60(freshRow) {
		t.Fatal("fresh row must not be marked stale")
	}
	if got := quotaFreshnessText60(freshRow, now); got != "采样于 13:15:42" {
		t.Fatalf("fresh text = %q, want %q", got, "采样于 13:15:42")
	}

	// 瞬态失败回退缓存：显式展示“已陈旧”与真实历史采样时间
	staleRow := map[string]any{
		"errorKind": "rate_limited",
		"sampledAt": float64(prevDaySample),
		"stale":     true,
		"fiveHour":  float64(64),
	}
	if !quotaIsStale60(staleRow) {
		t.Fatal("stale cached row must be marked stale")
	}
	gotStale := quotaFreshnessText60(staleRow, now)
	if !strings.Contains(gotStale, "已陈旧") || !strings.Contains(gotStale, "12-20 22:05") {
		t.Fatalf("stale text = %q, want stale cue + 12-20 22:05", gotStale)
	}

	// 无真实 sampledAt（0、缺失、负值、NaN、字符串）：必须显示“未采样”，绝不伪造当前时间
	for _, bad := range []any{nil, float64(0), float64(-10), math.NaN(), math.Inf(1), "not-a-number"} {
		row := map[string]any{"sampledAt": bad}
		if got := quotaSampledAt60(row); got != 0 {
			t.Fatalf("quotaSampledAt60(%v) = %d, want 0", bad, got)
		}
		if text := quotaFreshnessText60(row, now); text != "未采样" {
			t.Fatalf("quotaFreshnessText60(%v) = %q, want 未采样", bad, text)
		}
	}
}

func TestQuotaStateCleanUpgradeCorruptInputs(t *testing.T) {
	// 1. Clean install: empty snapshot
	cleanState := map[string]any{}
	if got := quotaReadings60(cleanState); len(got) != 0 {
		t.Fatalf("clean state readings = %d, want 0", len(got))
	}

	// 2. Upgrade with legacy unsupported profile + live supported profile
	upgradeState := map[string]any{
		"readings": []any{
			map[string]any{
				"id":        "legacy-doubao",
				"provider":  "doubao",
				"name":      "豆包",
				"errorKind": "unsupported",
				"status":    "暂不支持实时采集",
				"sampledAt": float64(0),
				"stale":     false,
			},
			map[string]any{
				"id":        "ds-live",
				"provider":  "deepseek",
				"name":      "DeepSeek",
				"errorKind": "rate_limited",
				"status":    "触发限流（HTTP 429），请稍后重试",
				"sampledAt": float64(1760000123),
				"stale":     true,
				"metrics":   []any{map[string]any{"label": "账户余额", "value": "¥18.00"}},
			},
		},
	}
	rows := quotaReadings60(upgradeState)
	if len(rows) != 2 {
		t.Fatalf("upgrade readings = %d, want 2", len(rows))
	}
	if quotaNeedsAuth60(rows[0]) || quotaNeedsAuth60(rows[1]) {
		t.Fatal("neither unsupported nor rate_limited should trigger auth_error")
	}
	if quotaIsStale60(rows[0]) {
		t.Fatal("unsupported legacy row must not be marked stale")
	}
	if !quotaIsStale60(rows[1]) {
		t.Fatal("cached rate_limited row must be marked stale")
	}

	// 3. Corrupt / malformed snapshot entries must not panic
	corruptState := map[string]any{
		"readings": []any{"bad-entry", 123, nil, map[string]any{"errorKind": 42, "sampledAt": "oops", "stale": "yes"}},
	}
	corruptRows := quotaReadings60(corruptState)
	if len(corruptRows) != 1 {
		t.Fatalf("corrupt readings filtered = %d, want 1", len(corruptRows))
	}
	if quotaNeedsAuth60(corruptRows[0]) {
		t.Fatal("malformed errorKind must not trigger auth_error")
	}
	if quotaSampledAt60(corruptRows[0]) != 0 {
		t.Fatal("malformed sampledAt must resolve to 0")
	}
}

func TestQuota60PageRendersDistinctErrorAndStaleStates(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.Connected = true
	a.State["pendingPage"] = ""
	a.Page = PageQuota60
	a.State["aiQuota"] = map[string]any{
		"settings": map[string]any{"enabled": true},
		"catalog": []any{
			map[string]any{"id": "deepseek", "name": "DeepSeek", "mode": "key"},
			map[string]any{"id": "openrouter", "name": "OpenRouter", "mode": "key"},
		},
		"readings": []any{
			map[string]any{
				"id":        "ds-rate",
				"provider":  "deepseek",
				"name":      "DeepSeek",
				"errorKind": "rate_limited",
				"status":    "触发限流（HTTP 429），请稍后重试",
				"sampledAt": float64(time.Now().Add(-5 * time.Minute).Unix()),
				"stale":     true,
				"fiveHour":  float64(72),
			},
			map[string]any{
				"id":        "legacy-doubao",
				"provider":  "doubao",
				"name":      "豆包",
				"errorKind": "unsupported",
				"status":    "暂不支持实时采集",
				"sampledAt": float64(0),
				"stale":     false,
			},
		},
	}

	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	tt.Frame()
	if tt.HasText("凭证失效") || tt.HasText("需重新授权") {
		t.Fatalf("rate_limited and unsupported must not render auth error copy: %v", tt.Texts())
	}
	if !tt.HasText("72%（旧）") {
		t.Fatalf("expected stale cached percentage badge in rendered page: %v", tt.Texts())
	}
	if !tt.HasText("暂不支持") {
		t.Fatalf("expected unsupported badge in rendered page: %v", tt.Texts())
	}
}
