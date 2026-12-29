// 原生「赞助支持」弹窗（内嵌支付宝收款码与微信赞赏码 + 赞助答谢名单）。
package ui

import (
	"bytes"
	"dotisle/settings/i18n"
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
	tr(i18n.KeyUiSponsorDialogAa1e6489),
}

var sponsorNoticeText = tr(i18n.KeyUiSponsorDialog20be95b9)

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
func (a *App) sponsorDialogView(w, h float32) {
	p := &a.Palette
	tk := buildNeoSwissTokens(p)
	dw := min(w-40, float32(620))
	dh := min(h-40, float32(548))
	open := true
	bitmaps := sponsorBitmaps()

	// TODO(mygo 1.0): ui.DialogBase takes a signal in 1.0, not a pointer: keep open in a *ui.Signal and pass it
	dialogBaseCompat(&open, func() {
		a.showSponsorDialog = false
		a.requestRebuild()
	}, func(backdrop, panel ui.Element) {
		// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
		backdrop.Style(s.Background(AlphaCol(0, 0.42)))
		// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
		// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
		// TODO(mygo 1.0): .Radius is an attribute now: put s.Radius(…) in the element's Style, given a signal or a function of the state
		// TODO(mygo 1.0): .Height is an attribute now: put s.Height(…) in the element's Style, given a signal or a function of the state
		// TODO(mygo 1.0): .Width is an attribute now: put s.Width(…) in the element's Style, given a signal or a function of the state
		panel.Style(s.Width(dw), s.Height(dh), s.Radius(16), s.Background(Col(tk.card)), s.BorderWidth(1), s.BorderColor(tk.hairline)).Label(tr(i18n.KeyUiCoui2057d0ceb6))
		panel.Children(func() {
			// 顶栏标题与关闭按钮
			nsLabel(tr(i18n.KeyUiCoui2057d0ceb6), 24, 20, dw-90, 19, 700, Col(tk.textPrimary))
			IconButton(p, tr(i18n.KeyUiSponsorDialog15424317), dw-58, 14, 38, 38, "close", false, true, func() {
				open = false
				a.showSponsorDialog = false
			})

			// 醒目备注提示条
			noticeW := dw - 48
			// TODO(mygo 1.0): .Width(noticeW) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(tk.accentSoft) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Border(AlphaCol(tk.accent, 0.28)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.BorderWidth(func() … {…}), s.BorderColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(s.Position(s.Absolute), s.Left(24), s.Top(56), s.Width(noticeW), s.Height(40), s.Radius(10), s.Background(tk.accentSoft), s.BorderWidth(1), s.BorderColor(AlphaCol(tk.accent, 0.28))).
				Children(func() {
					nsCentered(sponsorNoticeText, 12, 0, noticeW-24, 40, 12, 600, Col(tk.accent))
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
				{tr(i18n.KeyUiSponsorDialog66f1177d), tr(i18n.KeyUiSponsorDialog1f5e2fc2), 0x1677FF, bitmaps[0]},
				{tr(i18n.KeyUiSponsorDialog48889d53), tr(i18n.KeyUiSponsorDialog72c5f775), 0x07C160, bitmaps[1]},
			}

			// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
			for i, ch := range channels {
				cx := 24 + float32(i)*(qrCardW+cardGap)
				// TODO(mygo 1.0): .Left(cx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Width(qrCardW) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Background(Col(tk.control)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Border(tk.hairline) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.BorderWidth(func() … {…}), s.BorderColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(s.Position(s.Absolute), s.Left(cx), s.Top(qrY), s.Width(qrCardW), s.Height(qrCardH), s.Radius(14), s.Background(Col(tk.control)), s.BorderWidth(1), s.BorderColor(tk.hairline)).Children(func() {
					// 顶部品牌色指示点与标题
					// TODO(mygo 1.0): .Background(Col(ch.rgb)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
					ui.Box().Style(s.Position(s.Absolute), s.Left(14), s.Top(16), s.Width(8), s.Height(8), s.Radius(4), s.Background(Col(ch.rgb))).IgnoreInput(true)
					nsLabel(ch.title, 28, 11, qrCardW-42, 13.5, 600, Col(tk.textPrimary))

					// 纯白圆角二维码底托（深色模式下也能极速识别扫码）
					imgPad := float32(12)
					imgW := qrCardW - imgPad*2
					imgH := qrCardH - 72
					// TODO(mygo 1.0): .Width(imgW) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
					ui.Box().Style(s.Position(s.Absolute), s.Left(imgPad), s.Top(38), s.Width(imgW), s.Height(imgH), s.Radius(10), s.Background(Col(0xFFFFFF)), s.Overflow(s.Clip)).Children(func() {
						if ch.bmp != nil {
							// TODO(mygo 1.0): .Width(imgW - 8) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
							// TODO(mygo 1.0): .Height(imgH - 8) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
							ui.Image(ch.bmp).
								Fit(ui.Contain).Style(s.Position(s.Absolute), s.Left(4), s.Top(4), s.Width(imgW-8), s.Height(imgH-8)).
								IgnoreInput(true)
						}
					})
					nsCentered(ch.sub, 0, qrCardH-28, qrCardW, 22, 11.5, 500, tk.textSecondary)
				})
			}

			// 底部赞助答谢名单区
			listY := qrY + qrCardH + 12
			listH := float32(78)
			// TODO(mygo 1.0): .Top(listY) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(tk.control)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Border(tk.hairline) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.BorderWidth(func() … {…}), s.BorderColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(s.Position(s.Absolute), s.Left(24), s.Top(listY), s.Width(dw-48), s.Height(listH), s.Radius(12), s.Background(Col(tk.control)), s.BorderWidth(1), s.BorderColor(tk.hairline)).Children(func() {
				nsLabel(tr(i18n.KeyUiSponsorDialogFa4cb9b6), 16, 12, dw-80, 12.5, 600, Col(tk.textPrimary))
				body := tr(i18n.KeyUiSponsorDialog18eae85f)
				if len(sponsorHonorRoll) > 0 {
					body = strings.Join(sponsorHonorRoll, "  ·  ")
				}
				nsLabel(body, 16, 40, dw-80, 12, 400, tk.textSecondary)
			})

			// 底部确认按钮
			neoSwissButton(tk, tr(i18n.KeyUiSponsorDialog3c5246ba), dw-124, dh-50, 100, 34, tr(i18n.KeyCommonActionClose), false, true, func() {
				open = false
				a.showSponsorDialog = false
			})
		})
	})

	if !open {
		a.showSponsorDialog = false
		a.Refresh()
	}
}
