// 原生「赞助支持」弹窗（内嵌支付宝收款码与微信赞赏码 + 赞助答谢名单）。
package ui

import (
	"bytes"
	_ "embed"
	"image/jpeg"
	"strings"
	"sync"

	"dotisle/settings/ui/core"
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

// sponsorDialogView 渲染原生双码赞助与答谢名单弹窗，
// 矮视口下自动通过内部 ScrollView 承载主体内容，杜绝底部关闭按钮压盖答谢名单。
func (a *App) sponsorDialogView(w, h float32) {
	p := &a.Palette
	tk := buildNeoSwissTokens(p)
	lay := core.ComputeSponsorDialogLayout(w, h)
	dw, dh := lay.DialogW, lay.DialogH
	bitmaps := sponsorBitmaps()

	guard := core.NewDialogDismissGuard(nil, func() {
		a.showSponsorDialog = false
		a.requestRebuild()
	})
	openSig := ui.NewSignal(true)
	dismiss := func() {
		if guard.Dismiss() && openSig.Peek() {
			openSig.Set(false)
		}
	}
	ui.Effect(func() {
		if !openSig.Get() && guard.Open() {
			guard.Dismiss()
		}
	})

	ui.DialogBase(openSig, func(backdrop, panel ui.Element) {
		backdrop.Style(s.Background(AlphaCol(0, 0.42)))
		panel.Style(s.Width(dw), s.Height(dh), s.Radius(16), s.Background(Col(tk.card)), s.BorderWidth(1), s.BorderColor(tk.hairline)).Label("赞助支持点屿")
		panel.Children(func() {
			// 顶栏标题与关闭按钮（固定顶部）
			nsLabel("赞助支持点屿", 24, 20, max(float32(120), dw-90), 19, 700, Col(tk.textPrimary))
			IconButton(p, "关闭赞助窗口", dw-58, 14, 38, 38, "close", false, true, dismiss)

			// 中间主体区：在矮视口自动内部滚动，与底部关闭按钮严格保持非负安全间隙。
			innerW := max(float32(200), dw-48)
			bodyContentH := max(lay.BodyH, lay.BodyContentH)
			scrollContainer60("sponsor-dialog-body", 24, lay.BodyTop, innerW, lay.BodyH, &a.sponsorScroll).Children(func() {
				ui.Box().Style(s.Width(innerW), s.Height(bodyContentH)).Children(func() {
					// 醒目备注提示条
					ui.Box().Style(
						s.Position(s.Absolute), s.Left(0), s.Top(lay.NoticeTop),
						s.Width(innerW), s.Height(lay.NoticeH), s.Radius(10),
						s.Background(tk.accentSoft), s.BorderWidth(1), s.BorderColor(AlphaCol(tk.accent, 0.28)),
					).Children(func() {
						nsCentered(sponsorNoticeText, 12, 0, max(float32(120), innerW-24), lay.NoticeH, 12, 600, Col(tk.accent))
					})

					// 左右双栏高清收款码（支付宝 + 微信赞赏）
					cardGap := float32(14)
					qrCardW := (innerW - cardGap) / 2
					qrCardH := lay.QRCardH
					qrY := lay.QRTop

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
						cx := float32(i) * (qrCardW + cardGap)
						ui.Box().Style(
							s.Position(s.Absolute), s.Left(cx), s.Top(qrY),
							s.Width(qrCardW), s.Height(qrCardH), s.Radius(14),
							s.Background(Col(tk.control)), s.BorderWidth(1), s.BorderColor(tk.hairline),
						).Children(func() {
							ui.Box().Style(s.Position(s.Absolute), s.Left(14), s.Top(16), s.Width(8), s.Height(8), s.Radius(4), s.Background(Col(ch.rgb))).IgnoreInput(true)
							nsLabel(ch.title, 28, 11, max(float32(60), qrCardW-42), 13.5, 600, Col(tk.textPrimary))

							imgPad := float32(12)
							imgW := max(float32(40), qrCardW-imgPad*2)
							imgH := max(float32(40), qrCardH-72)
							ui.Box().Style(s.Position(s.Absolute), s.Left(imgPad), s.Top(38), s.Width(imgW), s.Height(imgH), s.Radius(10), s.Background(Col(0xFFFFFF)), s.Overflow(s.Clip)).Children(func() {
								if ch.bmp != nil {
									ui.Image(ch.bmp).
										Fit(ui.Contain).Style(s.Position(s.Absolute), s.Left(4), s.Top(4), s.Width(max(float32(20), imgW-8)), s.Height(max(float32(20), imgH-8))).
										IgnoreInput(true)
								}
							})
							nsCentered(ch.sub, 0, qrCardH-28, qrCardW, 22, 11.5, 500, tk.textSecondary)
						})
					}

					// 底部赞助答谢名单区
					ui.Box().Style(
						s.Position(s.Absolute), s.Left(0), s.Top(lay.HonorTop),
						s.Width(innerW), s.Height(lay.HonorH), s.Radius(12),
						s.Background(Col(tk.control)), s.BorderWidth(1), s.BorderColor(tk.hairline),
					).Children(func() {
						nsLabel("赞助答谢名单", 16, 12, max(float32(120), innerW-32), 12.5, 600, Col(tk.textPrimary))
						body := "虚位以待 · 捐赠时备注您的 ID 后将同步收录至此处与 README 答谢名单"
						if len(sponsorHonorRoll) > 0 {
							body = strings.Join(sponsorHonorRoll, "  ·  ")
						}
						nsLabel(body, 16, 40, max(float32(120), innerW-32), 12, 400, tk.textSecondary)
					})
				})
			})

			// 底部确认按钮（固定底部，与主体区保持严格安全间隙）
			neoSwissButton(tk, "关闭赞助支持", dw-124, lay.CloseBtnTop, 100, lay.CloseBtnH, "关闭", false, true, dismiss)
		})
	})
}
