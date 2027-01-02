package ui

import (
	"strings"
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestFeedback60PageAndSurveyURL(t *testing.T) {
	if !feedbackURLValid60(feedbackSurveyURL60) {
		t.Fatalf("official survey URL rejected: %q", feedbackSurveyURL60)
	}
	if feedbackURLValid60("http://wj.qq.com/s2/29262924/kyy4/") || feedbackURLValid60("https://evil.example/s2/1") {
		t.Fatal("unsafe survey URL should be rejected")
	}

	a := newTestApp(t)
	a.Connected = true
	a.State["version"] = "6.0.3"
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)

	summary := a.feedbackEnvSummary60()
	if !strings.Contains(summary, "DotIsle v6.0.3") || !strings.Contains(summary, "已连接") {
		t.Fatalf("unexpected env summary: %q", summary)
	}

	tt := ui.NewTester(a.viewDynamic(func() { a.feedback60Body(&a.Palette, 20, 16, 860) }), 900, 620)
	tt.Frame()
	if !tt.HasText("点屿意见与反馈问卷") || !tt.HasText(feedbackSurveyURL60) {
		t.Fatal("feedback page missing survey headline or URL")
	}
	for _, label := range []string{"立即填写点屿反馈问卷", "在默认浏览器打开问卷", "复制反馈问卷链接", "复制脱敏环境信息"} {
		if _, ok := tt.AccessNamed(label); !ok {
			t.Fatalf("feedback page missing control %q", label)
		}
	}
}
