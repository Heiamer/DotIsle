package ui

import (
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

// §3.2 隐藏了不可用的"上岛规则与提醒"卡片：不允许出现"原生暂不可用"字样，
// 且左侧规则卡片原先对应的区域点击不会触发提示或写本地偏好。
func TestQuotaRules60UnavailableAndInert(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.State["pendingPage"] = ""
	a.Page = PageQuota60
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	tt.Frame()
	tt.Advance(400 * time.Millisecond)
	tt.Frame()
	for _, forbidden := range []string{
		"上岛规则与提醒",
		"原生暂不可用",
		"原生暂无低额度置顶命令，当前不可配置",
		"原生刷新间隔固定，当前不可配置",
		"托盘驻留由原生固定行为控制",
	} {
		if tt.HasText(forbidden) {
			t.Fatalf("hidden rules copy %q still rendered", forbidden)
		}
	}
	before := a.toast
	// 点击原左下方区域不得触发任何提示或写入配置。
	for _, y := range []float32{459, 514, 569} {
		tt.ClickAt(ui.Point{X: 504, Y: y})
		tt.Frame()
	}
	if a.toast != before {
		t.Fatalf("hidden rules region produced a toast: %q", a.toast)
	}
	if _, err := os.Stat(filepath.Join(a.Data, "quota-editor.json")); !os.IsNotExist(err) {
		t.Fatalf("hidden rules region wrote local preferences: %v", err)
	}
}
