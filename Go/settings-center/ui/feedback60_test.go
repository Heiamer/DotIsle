package ui

import (
	"archive/zip"
	"os"
	"strings"
	"testing"

	"dotisle/settings/diagnostics"
	"github.com/egoist/mygo/ui"
)

func TestFeedback60PageAndAIErrorReport(t *testing.T) {
	if !feedbackURLValid60(feedbackSurveyURL60) {
		t.Fatalf("official survey URL rejected: %q", feedbackSurveyURL60)
	}
	if feedbackURLValid60("http://wj.qq.com/s2/29262924/kyy4/") || feedbackURLValid60("https://evil.example/s2/1") {
		t.Fatal("unsafe survey URL should be rejected")
	}

	a := newTestApp(t)
	a.Data = t.TempDir()
	a.Connected = true
	a.State["version"] = "6.0.3"
	a.State["displays"] = []any{
		map[string]any{"name": "DISPLAY1", "width": float64(2560), "height": float64(1440), "scale": float64(1.5)},
		map[string]any{"name": "DISPLAY2", "width": float64(1920), "height": float64(1080), "scale": float64(1.0)},
	}
	a.State["aiQuota"] = map[string]any{
		"settings": map[string]any{"enabled": true},
		"readings": []any{
			map[string]any{"provider": "cursor", "status": "登录凭证失效 Bearer secret_tok_999"},
		},
	}
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)

	// 模拟真实用户操作轨迹与一次失败命令
	a.navigate(PageIsland60)
	a.showIslandGroup60(2, 1)
	a.RecordRuntimeError(diagnostics.CategoryIPC, "COMMAND_REJECTED", "进度样式无效 token=sk-secret-123456", "update:ProgressBarStyle")
	a.pushToast("操作失败：进度样式无效")

	summary := a.feedbackEnvSummary60()
	if !strings.Contains(summary, "DotIsle v6.0.3") || !strings.Contains(summary, "已连接") {
		t.Fatalf("unexpected env summary: %q", summary)
	}

	report := a.BuildAIErrorReport60()
	md := diagnostics.FormatAIReportMarkdown(report)
	for _, mustContain := range []string{
		"DotIsle 错误与诊断报告",
		"AI Triage Findings",
		"GO_RUNTIME_ERRORS",
		"AI_QUOTA_SOURCE_ERRORS",
		"MULTI_MONITOR_MIXED_DPI",
		"最近用户操作与 IPC 轨迹",
		"COMMAND_REJECTED",
	} {
		if !strings.Contains(md, mustContain) {
			t.Fatalf("AI error report markdown missing %q:\n%s", mustContain, md)
		}
	}
	for _, secret := range []string{"secret_tok_999", "sk-secret-123456"} {
		if strings.Contains(md, secret) {
			t.Fatalf("secret %q leaked into AI error report markdown", secret)
		}
	}

	// 验证 .md 与 .zip 导出均落盘且 ZIP 内嵌 ERROR_REPORT_FOR_AI.md
	mdPath, err := a.ExportAIErrorReportFile60()
	if err != nil {
		t.Fatalf("ExportAIErrorReportFile60 failed: %v", err)
	}
	mdBytes, err := os.ReadFile(mdPath)
	if err != nil || !strings.Contains(string(mdBytes), report.ReportID[:11]) {
		t.Fatalf("exported md file unreadable or missing report header: err=%v", err)
	}
	zipPath, err := a.ExportAIErrorBundleZIP60()
	if err != nil {
		t.Fatalf("ExportAIErrorBundleZIP60 failed: %v", err)
	}
	zr, err := zip.OpenReader(zipPath)
	if err != nil {
		t.Fatalf("open exported zip: %v", err)
	}
	defer zr.Close()
	foundAI := false
	for _, f := range zr.File {
		if f.Name == "ERROR_REPORT_FOR_AI.md" {
			foundAI = true
			break
		}
	}
	if !foundAI {
		t.Fatal("exported diagnostic ZIP missing ERROR_REPORT_FOR_AI.md")
	}

	tt := ui.NewTester(a.viewDynamic(func() { a.feedback60Body(&a.Palette, 20, 16, 860) }), 900, 760)
	tt.Frame()
	if !tt.HasText("点屿意见与反馈问卷") || !tt.HasText(feedbackSurveyURL60) || !tt.HasText("一键错误报告（开发者 / AI 排障格式）") {
		t.Fatal("feedback page missing survey headline, URL, or error report workbench")
	}
	for _, label := range []string{
		"立即填写点屿反馈问卷",
		"在默认浏览器打开问卷",
		"复制反馈问卷链接",
		"复制完整错误报告",
		"导出错误报告文件",
		"导出完整诊断包",
		"刷新错误报告抓取",
	} {
		if _, ok := tt.AccessNamed(label); !ok {
			t.Fatalf("feedback page missing control %q", label)
		}
	}
}
