// 原生「赞助支持」弹窗（内嵌支付宝收款码与微信赞赏码 + 赞助答谢名单）。
package ui

import (
	"bytes"
	_ "embed"
	"image/jpeg"
	"strings"
	"sync"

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

var sponsorBitmaps = sync.OnceValue(func() [2]*ui.Bitmap {
	decode := func(raw []byte) *ui.Bitmap {
		img, err := jpeg.Decode(bytes.NewReader(raw))
		if err != nil {
			return nil
		}
		return ui.NewBitmap(img)
	}
	return [2]*ui.Bitmap{decode(sponsorAlipayJPG), decode(sponsorWechatJPG)}
})

// sponsorDialogView 渲染原生双码赞助与答谢名单弹窗。
func (a *App) sponsorDialogView(c *ui.Context, w, h float32) {
	p := &a.Palette
	tk := buildNeoSwissTokens(p)
	dw := min(w-40, float32(620))
	dh := min(h-40, float32(548))
	open := true
	bitmaps := sponsorBitmaps()

	ui.DialogBase(c, &open, func(backdrop, panel ui.Element) {
		backdrop.Background(AlphaCol(0, 0.42))
		panel.Width(dw).Height(dh).Radius(16).Background(Col(tk.card)).Border(1, tk.hairline).Label("赞助支持点屿")
		panel.Children(func() {
			// 顶栏标题与关闭按钮
			nsLabel(c, "赞助支持点屿", 24, 20, dw-90, 19, 700, Col(tk.textPrimary))
			IconButton(c, p, "关闭赞助窗口", dw-58, 14, 38, 38, "close", false, true, func() { open = false })

			// 醒目备注提示条
			noticeW := dw - 48
			ui.Box(c).Absolute().Left(24).Top(56).Width(noticeW).Height(40).
				Radius(10).Background(tk.accentSoft).Border(1, AlphaCol(tk.accent, 0.28)).
				Children(func() {
					nsCentered(c, sponsorNoticeText, 12, 0, noticeW-24, 40, 12, 600, Col(tk.accent))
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
				ui.Box(c).Absolute().Left(cx).Top(qrY).Width(qrCardW).Height(qrCardH).
					Radius(14).Background(Col(tk.control)).Border(1, tk.hairline).Children(func() {
					// 顶部品牌色指示点与标题
					ui.Box(c).Absolute().Left(14).Top(16).Width(8).Height(8).Radius(4).Background(Col(ch.rgb)).IgnoreInput(true)
					nsLabel(c, ch.title, 28, 11, qrCardW-42, 13.5, 600, Col(tk.textPrimary))

					// 纯白圆角二维码底托（深色模式下也能极速识别扫码）
					imgPad := float32(12)
					imgW := qrCardW - imgPad*2
					imgH := qrCardH - 72
					ui.Box(c).Absolute().Left(imgPad).Top(38).Width(imgW).Height(imgH).
						Radius(10).Background(Col(0xFFFFFF)).Clip().Children(func() {
						if ch.bmp != nil {
							ui.Image(c, ch.bmp).Absolute().Left(4).Top(4).Width(imgW - 8).Height(imgH - 8).
								Fit(ui.Contain).IgnoreInput(true)
						}
					})
					nsCentered(c, ch.sub, 0, qrCardH-28, qrCardW, 22, 11.5, 500, tk.textSecondary)
				})
			}

			// 底部赞助答谢名单区
			listY := qrY + qrCardH + 12
			listH := float32(78)
			ui.Box(c).Absolute().Left(24).Top(listY).Width(dw-48).Height(listH).
				Radius(12).Background(Col(tk.control)).Border(1, tk.hairline).Children(func() {
				nsLabel(c, "赞助答谢名单", 16, 12, dw-80, 12.5, 600, Col(tk.textPrimary))
				body := "虚位以待 · 捐赠时备注您的 ID 后将同步收录至此处与 README 答谢名单"
				if len(sponsorHonorRoll) > 0 {
					body = strings.Join(sponsorHonorRoll, "  ·  ")
				}
				nsLabel(c, body, 16, 40, dw-80, 12, 400, tk.textSecondary)
			})

			// 底部确认按钮
			neoSwissButton(c, tk, "关闭赞助支持", dw-124, dh-50, 100, 34, "关闭", false, true, func() {
				open = false
			})
		})
	})

	if !open {
		a.showSponsorDialog = false
		a.Refresh()
	}
}
