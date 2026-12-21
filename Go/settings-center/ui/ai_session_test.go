package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestAiSessionCardTogglesAndActions(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Connected = true
	a.State["aiSessions"] = map[string]any{
		"settings": map[string]any{
			"enabled":         true,
			"claude":          true,
			"codex":           true,
			"gemini":          true,
			"activeWindowSec": float64(600),
			"allowApproval":   true,
			"jumpToWindow":    true,
		},
		"sessions": []any{
			map[string]any{
				"id":             "claude-s1",
				"agent":          "claude",
				"name":           "Claude Code",
				"project":        "DotIsle",
				"status":         "waiting_approval",
				"currentTool":    "Bash",
				"approvalId":     "apr-1",
				"approvalPrompt": "Run tests?",
				"canApprove":     true,
				"canFocus":       true,
			},
		},
		"activeCount":      float64(1),
		"pendingApprovals": float64(1),
	}

	var calls []struct {
		cmd   string
		value map[string]any
	}
	a.onCommand = func(name string, value any) {
		m, _ := value.(map[string]any)
		calls = append(calls, struct {
			cmd   string
			value map[string]any
		}{cmd: name, value: m})
	}

	tkn := theme60(&a.Palette)
	tt := ui.NewTester(func(c *ui.Context) {
		a.quotaSessions60(c, &tkn, 16, 16, 360)
	}, 400, 420)
	tt.Frame()

	if !tt.HasText("AI 会话追踪") || !tt.HasText("Claude Code · DotIsle") {
		t.Fatalf("missing expected AI session card texts: %v", tt.Texts())
	}

	if err := tt.Click("批准 Claude Code · DotIsle"); err != nil {
		t.Fatalf("failed to click approve: %v", err)
	}
	tt.Frame()
	if err := tt.Click("拒绝 Claude Code · DotIsle"); err != nil {
		t.Fatalf("failed to click reject: %v", err)
	}
	tt.Frame()
	if err := tt.Click("跳回 Claude Code · DotIsle"); err != nil {
		t.Fatalf("failed to click jump: %v", err)
	}
	tt.Frame()
	if err := tt.Click("追踪 Codex"); err != nil {
		t.Fatalf("failed to toggle codex chip: %v", err)
	}
	tt.Frame()

	if len(calls) != 4 {
		t.Fatalf("expected 4 commands, got %d: %+v", len(calls), calls)
	}
	if calls[0].cmd != "aiSessionRespond" || calls[0].value["sessionId"] != "claude-s1" || calls[0].value["action"] != "approve" {
		t.Fatalf("unexpected approve command: %+v", calls[0])
	}
	if calls[1].cmd != "aiSessionRespond" || calls[1].value["action"] != "reject" {
		t.Fatalf("unexpected reject command: %+v", calls[1])
	}
	if calls[2].cmd != "aiSessionFocus" || calls[2].value["sessionId"] != "claude-s1" {
		t.Fatalf("unexpected focus command: %+v", calls[2])
	}
	if calls[3].cmd != "aiSessionConfigure" || calls[3].value["codex"] != false {
		t.Fatalf("unexpected configure command: %+v", calls[3])
	}
}

func TestAiSessionCardHonestEmptyState(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Connected = true
	a.State["aiSessions"] = map[string]any{
		"settings": map[string]any{"enabled": true},
		"sessions": []any{},
	}
	tkn := theme60(&a.Palette)
	tt := ui.NewTester(func(c *ui.Context) {
		a.quotaSessions60(c, &tkn, 16, 16, 360)
	}, 400, 360)
	tt.Frame()

	if !tt.HasText("未检测到运行中的本地 AI 编码 Agent") {
		t.Fatalf("expected honest empty state copy, got: %v", tt.Texts())
	}
}
