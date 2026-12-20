package ui

import (
	"bytes"
	_ "embed"
	"image"
	"image/draw"
	"image/png"
	"sync"

	"dotisle/settings/i18n"
	"github.com/egoist/mygo/ui"
)

//go:embed assets/sponsor-wechat.png
var sponsorWechatPNG []byte

//go:embed assets/sponsor-alipay.png
var sponsorAlipayPNG []byte

var sponsorWallNames = []string{
	"💖 爱发电用户_cd84b",
}

func decodeSponsorPNG(raw []byte) *ui.Bitmap {
	img, err := png.Decode(bytes.NewReader(raw))
	if err != nil {
		return nil
	}
	b := img.Bounds()
	rgba := image.NewRGBA(image.Rect(0, 0, b.Dx(), b.Dy()))
	draw.Draw(rgba, rgba.Bounds(), img, b.Min, draw.Src)
	return ui.NewBitmap(rgba)
}

var sponsorBitmaps = sync.OnceValue(func() [2]*ui.Bitmap {
	return [2]*ui.Bitmap{
		decodeSponsorPNG(sponsorWechatPNG),
		decodeSponsorPNG(sponsorAlipayPNG),
	}
})

func (a *App) openSponsorDialog() {
	a.sponsorOpen = true
	a.Refresh()
}

func (a *App) closeSponsorDialog() {
	if !a.sponsorOpen {
		return
	}
	a.sponsorOpen = false
	a.Refresh()
}

func (a *App) sponsorDialogView(c *ui.Context, width, height float32) {
	t := theme60(&a.Palette)
	ts := textScale(c)
	dw := min(max(float32(460), width-48), float32(640))
	dh := min(max(float32(480), height-48), float32(560))

	const (
		roseAccent  uint32 = 0xFF4F7B
		wechatBrand uint32 = 0x07C160
		alipayBrand uint32 = 0x1677FF
	)

	open := true
	ui.DialogBase(c, &open, func(backdrop, panel ui.Element) {
		backdrop.Background(AlphaCol(0, 0.42))
		panel.Width(dw).Height(dh).Radius(20).Background(Col(t.surface)).
			Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)).
			Label(i18n.Tr("支持与赞助"))
		if !t.dark {
			panel.Shadow(0, 12, 32, 0, AlphaCol(0x0F172A, 0.16))
		}
		panel.Children(func() {
			padX := float32(24)
			innerW := dw - padX*2

			// Header: Rose heart badge + title + subtitle + close button
			ui.Box(c).Absolute().Left(padX).Top(20).Width(38).Height(38).Radius(11).
				Background(AlphaCol(roseAccent, 0.14)).Justify(ui.Center).AlignItems(ui.Center).IgnoreInput(true).Children(func() {
				ui.Text(c, "♥").FontSize(17 * ts).FontWeight(700).TextColor(Col(roseAccent)).IgnoreInput(true)
			})
			label60(c, i18n.Tr("支持与赞助"), padX+50, 19, 17, t.text, 700, innerW-120)
			label60(c, i18n.Tr("点屿由个人独立开源维护，感谢每一份鼓励与支持"), padX+50, 42, 12, t.secondary, 400, innerW-120)

			closeBtn := ui.ButtonBase(c).Key("sponsor-dialog-close").Absolute().Left(dw - padX - 32).Top(22).Width(32).Height(32).
				Radius(10).Background(Col(t.inset)).Label(i18n.Tr("关闭")).Cursor(ui.CursorPointer)
			if closeBtn.Hovered() {
				closeBtn.Background(Col(t.hover))
			}
			if closeBtn.Clicked() {
				a.closeSponsorDialog()
			}
			closeBtn.Children(func() {
				ui.Box(c).Fill().Justify(ui.Center).AlignItems(ui.Center).IgnoreInput(true).Children(func() {
					ui.Text(c, "✕").FontSize(12 * ts).FontWeight(600).TextColor(Col(t.secondary)).IgnoreInput(true)
				})
			})

			// Prominent transfer note banner
			noteY := float32(72)
			noteH := float32(40)
			noteBg := AlphaCol(roseAccent, 0.10)
			noteInk := uint32(0xBE123C)
			if t.dark {
				noteBg = AlphaCol(roseAccent, 0.16)
				noteInk = 0xFFBDD0
			}
			ui.Box(c).Absolute().Left(padX).Top(noteY).Width(innerW).Height(noteH).Radius(12).
				Background(noteBg).Border(1, AlphaCol(roseAccent, 0.28)).
				Justify(ui.Center).AlignItems(ui.Center).IgnoreInput(true).Children(func() {
				ui.Text(c, i18n.Tr("请在转账的时候备注您的id，以便我们将您的id写在捐赠名单上")).
					FontSize(12 * ts).FontWeight(600).TextColor(Col(noteInk)).IgnoreInput(true)
			})

			// Side-by-side WeChat & Alipay QR cards
			qrY := noteY + noteH + 14
			wallH := float32(94)
			qrH := max(float32(220), dh-qrY-wallH-34)
			qrGap := float32(14)
			qrCardW := (innerW - qrGap) / 2
			bmps := sponsorBitmaps()

			renderQRCard := func(x float32, title, subtitle, chip string, brand uint32, bmp *ui.Bitmap) {
				cardBg := t.inset
				if t.dark {
					cardBg = t.control
				}
				ui.Box(c).Absolute().Left(x).Top(qrY).Width(qrCardW).Height(qrH).Radius(16).
					Background(Col(cardBg)).Border(1, AlphaCol(brand, 0.30)).IgnoreInput(true).Children(func() {
					// Brand dot + title + subtitle
					ui.Box(c).Absolute().Left(14).Top(17).Width(9).Height(9).Radius(4.5).
						Background(Col(brand)).IgnoreInput(true)
					label60(c, i18n.Tr(title), 29, 12, 13.5, t.text, 700, qrCardW-96)
					label60(c, i18n.Tr(subtitle), 29, 32, 11, t.secondary, 400, qrCardW-44)

					// Brand pill
					ui.Box(c).Absolute().Left(qrCardW - 66).Top(12).Width(52).Height(20).Radius(10).
						Background(AlphaCol(brand, 0.14)).Justify(ui.Center).AlignItems(ui.Center).IgnoreInput(true).Children(func() {
						ui.Text(c, chip).FontSize(10 * ts).FontWeight(600).TextColor(Col(brand)).IgnoreInput(true)
					})

					// Pure white QR backing frame (always #FFFFFF in both light & dark modes)
					frameY := float32(56)
					frameH := max(float32(120), qrH-frameY-14)
					frameW := qrCardW - 28
					ui.Box(c).Absolute().Left(14).Top(frameY).Width(frameW).Height(frameH).Radius(14).
						Background(Col(0xFFFFFF)).Border(1, AlphaCol(0xCBD5E1, 0.7)).IgnoreInput(true).Children(func() {
						if bmp != nil {
							pad := float32(10)
							ui.Image(c, bmp).Absolute().Left(pad).Top(pad).
								Width(max(float32(32), frameW-pad*2)).Height(max(float32(32), frameH-pad*2)).
								Fit(ui.Contain).Label(i18n.Tr(title)).IgnoreInput(true)
						}
					})
				})
			}

			renderQRCard(padX, "微信赞赏码", "打开微信扫一扫", "WeChat", wechatBrand, bmps[0])
			renderQRCard(padX+qrCardW+qrGap, "支付宝收款码", "打开支付宝扫一扫", "Alipay", alipayBrand, bmps[1])

			// Donor wall / 捐赠名单 · 致谢墙
			wallY := qrY + qrH + 14
			wallBg := t.inset
			if t.dark {
				wallBg = t.control
			}
			ui.Box(c).Absolute().Left(padX).Top(wallY).Width(innerW).Height(wallH).Radius(14).
				Background(Col(wallBg)).Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)).
				IgnoreInput(true).Children(func() {
				label60(c, i18n.Tr("捐赠名单 · 致谢墙"), 16, 12, 13, t.text, 700, 180)
				label60(c, i18n.Tr("感谢以下朋友的赞助支持，你们的鼓励是点屿持续更新的最大动力"), 16, 32, 11, t.secondary, 400, innerW-32)

				chipX := float32(16)
				chipY := float32(54)
				for _, name := range sponsorWallNames {
					chipW := min(innerW-32, float32(204))
					ui.Box(c).Absolute().Left(chipX).Top(chipY).Width(chipW).Height(28).Radius(14).
						Background(AlphaCol(roseAccent, 0.14)).Border(1, AlphaCol(roseAccent, 0.30)).
						Justify(ui.Center).AlignItems(ui.Center).IgnoreInput(true).Children(func() {
						ui.Text(c, name).FontSize(12 * ts).FontWeight(600).TextColor(Col(t.text)).IgnoreInput(true)
					})
					chipX += chipW + 8
				}
			})
		})
	})
	if !open {
		a.closeSponsorDialog()
	}
}
