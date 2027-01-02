// 原生「赞助支持」弹窗（内嵌支付宝收款码与微信赞赏码 + 赞助答谢名单）。
package ui

import (
	"bytes"
	_ "embed"
	"image/jpeg"
	"strings"
	"sync"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

//go:embed sponsor_qr/alipay.jpg
var sponsorAlipayJPG []byte

//go:embed sponsor_qr/wechat.jpg
var sponsorWechatJPG []byte

// sponsorHonorRoll 与 README.md「赞助答谢名单」保持同步。
var sponsorHonorRoll = []string{
	"爱发电用户_cd84b",
}

const sponsorNoticeText = "请您捐赠时备注您的id 以便我们将您登记上感谢名单，谢谢您对点屿的支持"

var (
	sponsorBitmapsMu     sync.Mutex
	sponsorBitmapsCached [2]*ui.Bitmap
	sponsorBitmapsLoaded bool
)

func sponsorBitmaps() [2]*ui.Bitmap {
	sponsorBitmapsMu.Lock()
	defer sponsorBitmapsMu.Unlock()
	if sponsorBitmapsLoaded {
		return sponsorBitmapsCached
	}
	decode := func(raw []byte) *ui.Bitmap {
		img, err := jpeg.Decode(bytes.NewReader(raw))
		if err != nil {
			return nil
		}
		return ui.NewBitmap(img)
	}
	sponsorBitmapsCached = [2]*ui.Bitmap{decode(sponsorAlipayJPG), decode(sponsorWechatJPG)}
	sponsorBitmapsLoaded = true
	return sponsorBitmapsCached
}

func clearSponsorBitmaps() {
	sponsorBitmapsMu.Lock()
	sponsorBitmapsCached = [2]*ui.Bitmap{}
	sponsorBitmapsLoaded = false
	sponsorBitmapsMu.Unlock()
}

// sponsorDialogView 渲染原生双码赞助与答谢名单弹窗。
func (a *App) sponsorDialogView(w, h float32) {
	p := &a.Palette
	t := theme60(p)
	dw := min(w-40, float32(620))
	dh := min(h-40, float32(548))
	open := true
	bitmaps := sponsorBitmaps()

	dialogBaseCompat(&open, func() {
		a.showSponsorDialog = false
		a.requestRebuild()
	}, func(backdrop, panel ui.Element) {
		backdrop.Style(s.Background(AlphaCol(0, 0.42)))
		panel.Style(s.Width(dw), s.Height(dh)).Label("赞助支持点屿")
		modalSurface60(&panel, &t)
		panel.Children(func() {
			// 顶栏标题与关闭按钮
			heading60("赞助支持点屿", 24, 20, 18, t.text, dw-90)
			shellIconButton60(&t, "sponsor-close", "关闭赞助窗口", "close", dw-48, 16, 32, func() {
				open = false
				a.showSponsorDialog = false
			})

			// 醒目备注提示条
			noticeW := dw - 48
			ui.Box().Style(s.Position(s.Absolute), s.Left(24), s.Top(56), s.Width(noticeW), s.Height(40), s.Radius(10), s.Background(AlphaCol(t.blue, 0.12)), s.BorderWidth(1), s.BorderColor(AlphaCol(t.blue, 0.28))).
				Children(func() {
					centered60(sponsorNoticeText, 12, 0, noticeW-24, 40, 12, t.blue, 600)
				})

			// 左右双栏高清收款码（支付宝 + 微信赞赏）
			cardGap := float32(14)
			qrCardW := (dw - 48 - cardGap) / 2
			qrCardH := float32(288)
			qrY := float32(108)

			channels := [2]struct {
				title string
				sub   string
				rgb   uint32
				bmp   *ui.Bitmap
			}{
				{"支付宝", "打开支付宝扫一扫", 0x1677FF, bitmaps[0]},
				{"微信赞赏", "打开微信扫一扫", 0x07C160, bitmaps[1]},
			}

			for i, ch := range channels {
				cx := 24 + float32(i)*(qrCardW+cardGap)
				ui.Box().Style(s.Position(s.Absolute), s.Left(cx), s.Top(qrY), s.Width(qrCardW), s.Height(qrCardH), s.Radius(14), s.Background(Col(t.inset)), s.BorderWidth(1), hairline60(&t)).Children(func() {
					ui.Box().Style(s.Position(s.Absolute), s.Left(14), s.Top(16), s.Width(8), s.Height(8), s.Radius(4), s.Background(Col(ch.rgb))).IgnoreInput(true)
					label60(ch.title, 28, 11, 13.5, t.text, 600, qrCardW-42)

					// 纯白圆角二维码底托（深色模式下也能极速识别扫码）
					imgPad := float32(12)
					imgW := qrCardW - imgPad*2
					imgH := qrCardH - 72
					ui.Box().Style(s.Position(s.Absolute), s.Left(imgPad), s.Top(38), s.Width(imgW), s.Height(imgH), s.Radius(10), s.Background(Col(0xFFFFFF)), s.Overflow(s.Clip)).Children(func() {
						if ch.bmp != nil {
							ui.Image(ch.bmp).
								Fit(ui.Contain).Style(s.Position(s.Absolute), s.Left(4), s.Top(4), s.Width(imgW-8), s.Height(imgH-8)).
								IgnoreInput(true)
						}
					})
					centered60(ch.sub, 0, qrCardH-28, qrCardW, 22, 12, t.secondary, 500)
				})
			}

			// 底部赞助答谢名单区
			listY := qrY + qrCardH + 12
			listH := float32(78)
			ui.Box().Style(s.Position(s.Absolute), s.Left(24), s.Top(listY), s.Width(dw-48), s.Height(listH), s.Radius(12), s.Background(Col(t.inset)), s.BorderWidth(1), hairline60(&t)).Children(func() {
				label60("赞助答谢名单", 16, 12, 12.5, t.text, 600, dw-80)
				body := "虚位以待 · 捐赠时备注您的 ID 后将同步收录至此处与 README 答谢名单"
				if len(sponsorHonorRoll) > 0 {
					body = strings.Join(sponsorHonorRoll, "  ·  ")
				}
				label60(body, 16, 40, 12, t.secondary, 400, dw-80)
			})

			// 底部确认按钮
			Button60(&t, "关闭赞助支持", dw-116, dh-50, 92, 34, "关闭", "", ButtonKindSecondary, true, func() {
				open = false
				a.showSponsorDialog = false
			}).Label("关闭赞助支持")
		})
	})

	if !open {
		a.showSponsorDialog = false
		a.Refresh()
	}
}
