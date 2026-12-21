package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

// TestSponsorDialogEmbeddedQRAndNoAfdian 验证赞助弹窗内嵌双码正常加载、提示文案与答谢名单完整，且无爱发电残留。
func TestSponsorDialogEmbeddedQRAndNoAfdian(t *testing.T) {
	bmps := sponsorBitmaps()
	if bmps[0] == nil || bmps[1] == nil {
		t.Fatal("内嵌的支付宝或微信赞赏码解码失败")
	}

	a := newTestApp(t)
	a.Connected = true
	a.showSponsorDialog = true
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	a.Palette.ReducedMotion = true

	tt := ui.NewTester(func(c *ui.Context) { a.sponsorDialogView(c, 920, 720) }, 920, 720)
	tt.Frame()

	for _, want := range []string{
		"赞助支持点屿",
		sponsorNoticeText,
		"支付宝",
		"微信赞赏",
		"赞助答谢名单",
		"爱发电用户_cd84b",
	} {
		if !tt.HasText(want) {
			t.Fatalf("赞助弹窗缺少必要文案: %s", want)
		}
	}
	if tt.HasText("afdian") {
		t.Fatal("赞助弹窗不应包含任何 afdian 链接")
	}

	if err := tt.Click("关闭赞助支持"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if a.showSponsorDialog {
		t.Fatal("点击关闭按钮后应关闭赞助弹窗")
	}
}
