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

type sponsorDialogLayout struct {
	padX         float32
	innerW       float32
	badgeSize    float32
	titleX       float32
	titleY       float32
	subY         float32
	headerH      float32
	bodyH        float32
	noteY        float32
	noteH        float32
	qrY          float32
	qrH          float32
	qrGap        float32
	qrCardW      float32
	qrTitleY     float32
	qrSubY       float32
	pillW        float32
	pillH        float32
	frameY       float32
	frameH       float32
	wallY        float32
	wallH        float32
	wallTitleY   float32
	wallSubY     float32
	chipY        float32
	chipW        float32
	chipH        float32
	bodyContentH float32
	needsScroll  bool
}

func computeSponsorDialogLayout(dw, dh, ts float32, donorCount int) sponsorDialogLayout {
	if ts < 1 {
		ts = 1
	}
	padX := float32(24)
	innerW := dw - padX*2
	badgeSize := max(float32(38), 38*min(ts, 1.35))
	titleX := padX + badgeSize + 12
	titleY := float32(19)
	titleLH := LineHeight(clampSize60(17) * ts)
	subLH := LineHeight(clampSize60(12) * ts)
	subY := titleY + titleLH + 4
	subLines := float32(1)
	if ts > 1.6 {
		subLines = 3
	} else if ts > 1.1 {
		subLines = 2
	}
	headerH := max(float32(72), subY+subLines*subLH+10)

	// Scrollable body starts at y=0 inside the scroll viewport below the header.
	noteY := float32(0)
	noteLines := float32(1)
	if ts > 1.5 {
		noteLines = 3
	} else if ts > 1.1 {
		noteLines = 2
	}
	noteH := max(float32(40), noteLines*LineHeight(clampSize60(12)*ts)+16)

	// Donor wall scaled geometry.
	wallTitleY := float32(12)
	wallTitleLH := LineHeight(clampSize60(13) * ts)
	wallSubY := wallTitleY + wallTitleLH + 4
	wallSubLH := LineHeight(clampSize60(11) * ts)
	wallSubLines := float32(1)
	if ts > 1.6 {
		wallSubLines = 3
	} else if ts > 1.1 {
		wallSubLines = 2
	}
	chipY := wallSubY + wallSubLines*wallSubLH + 8
	chipH := max(float32(28), LineHeight(clampSize60(12)*ts)+10)
	chipW := min(innerW-32, max(float32(204), 204*ts))
	chipRows := float32(1)
	if donorCount > 1 {
		perRow := max(1, int((innerW-32+8)/(chipW+8)))
		chipRows = float32((donorCount + perRow - 1) / perRow)
	}
	wallH := max(float32(94), chipY+chipRows*chipH+(chipRows-1)*8+14)

	// QR cards scaled geometry.
	qrY := noteY + noteH + 14
	qrGap := float32(14)
	qrCardW := (innerW - qrGap) / 2
	qrTitleY := float32(12)
	qrTitleLH := LineHeight(clampSize60(13.5) * ts)
	pillW := min(qrCardW*0.42, max(float32(52), 52*ts))
	pillH := max(float32(20), LineHeight(clampSize60(10)*ts)+4)
	qrSubY := qrTitleY + max(qrTitleLH, pillH) + 4
	qrSubLH := LineHeight(clampSize60(11) * ts)
	qrSubLines := float32(1)
	if ts > 1.3 {
		qrSubLines = 2
	}
	frameY := max(float32(56), qrSubY+qrSubLines*qrSubLH+8)
	minFrameH := float32(150)
	bodyH := max(float32(120), dh-headerH)
	qrH := max(frameY+minFrameH+14, max(float32(220), bodyH-qrY-wallH-34))
	frameH := max(float32(120), qrH-frameY-14)

	wallY := qrY + qrH + 14
	bodyContentH := wallY + wallH + 20

	return sponsorDialogLayout{
		padX:         padX,
		innerW:       innerW,
		badgeSize:    badgeSize,
		titleX:       titleX,
		titleY:       titleY,
		subY:         subY,
		headerH:      headerH,
		bodyH:        bodyH,
		noteY:        noteY,
		noteH:        noteH,
		qrY:          qrY,
		qrH:          qrH,
		qrGap:        qrGap,
		qrCardW:      qrCardW,
		qrTitleY:     qrTitleY,
		qrSubY:       qrSubY,
		pillW:        pillW,
		pillH:        pillH,
		frameY:       frameY,
		frameH:       frameH,
		wallY:        wallY,
		wallH:        wallH,
		wallTitleY:   wallTitleY,
		wallSubY:     wallSubY,
		chipY:        chipY,
		chipW:        chipW,
		chipH:        chipH,
		bodyContentH: bodyContentH,
		needsScroll:  bodyContentH > bodyH,
	}
}

func (a *App) sponsorDialogView(c *ui.Context, width, height float32) {
	t := theme60(&a.Palette)
	ts := textScale(c)
	hc := a.Palette.HighContrast
	dw := min(max(float32(460), width-48), float32(640))
	dh := min(max(float32(480), height-48), float32(560))
	lay := computeSponsorDialogLayout(dw, dh, ts, len(sponsorWallNames))

	roseAccent := t.sponsorRose
	wechatBrand := t.green
	alipayBrand := t.blue

	surfaceBorder := AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)
	if hc {
		surfaceBorder = Col(t.border)
	}

	open := true
	ui.DialogBase(c, &open, func(backdrop, panel ui.Element) {
		backdrop.Background(AlphaCol(0, 0.42))
		panel.Width(dw).Height(dh).Radius(20).Background(Col(t.surface)).
			Border(1, surfaceBorder).
			Label(i18n.Tr("支持与赞助"))
		if !t.dark && !hc {
			panel.Shadow(0, 12, 32, 0, AlphaCol(0x0F172A, 0.16))
		}
		panel.Children(func() {
			// Header: Rose heart badge + title + subtitle + close button
			badgeBg := AlphaCol(roseAccent, t.spec.SemIconBgAlpha())
			badgeBorder := ui.Transparent
			var badgeBorderW float32
			if hc {
				badgeBg = Col(t.inset)
				badgeBorder = Col(t.border)
				badgeBorderW = 1
			}
			badge := ui.Box(c).Absolute().Left(lay.padX).Top(20).Width(lay.badgeSize).Height(lay.badgeSize).Radius(11).
				Background(badgeBg).Justify(ui.Center).AlignItems(ui.Center).IgnoreInput(true)
			if badgeBorderW > 0 {
				badge.Border(badgeBorderW, badgeBorder)
			}
			badge.Children(func() {
				ui.Text(c, "♥").FontSize(17 * ts).FontWeight(700).TextColor(Col(roseAccent)).IgnoreInput(true)
			})
			headerTextW := max(float32(120), dw-lay.titleX-lay.padX-44)
			label60(c, i18n.Tr("支持与赞助"), lay.titleX, lay.titleY, 17, t.text, 700, headerTextW)
			label60(c, i18n.Tr("点屿由个人独立开源维护，感谢每一份鼓励与支持"), lay.titleX, lay.subY, 12, t.secondary, 400, headerTextW)

			closeBtn := ui.ButtonBase(c).Key("sponsor-dialog-close").Absolute().Left(dw - lay.padX - 32).Top(22).Width(32).Height(32).
				Radius(10).Background(Col(t.inset)).Label(i18n.Tr("关闭")).Cursor(ui.CursorPointer)
			if hc {
				closeBtn.Border(1, Col(t.border))
			}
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

			// Scrollable body keeps scaled content reachable without clipping or overlap.
			ui.Scroll(c).Key("sponsor-dialog-body").Absolute().Left(0).Top(lay.headerH).Width(dw).Height(lay.bodyH).Children(func() {
				ui.Box(c).Width(dw).Height(lay.bodyContentH).Children(func() {
					// Prominent transfer note banner
					noteBg := AlphaCol(roseAccent, t.spec.SemTagBgAlpha())
					noteBorder := AlphaCol(roseAccent, 0.30)
					if hc {
						noteBg = Col(t.inset)
						noteBorder = Col(t.border)
					}
					ui.Box(c).Absolute().Left(lay.padX).Top(lay.noteY).Width(lay.innerW).Height(lay.noteH).Radius(12).
						Background(noteBg).Border(1, noteBorder).
						Justify(ui.Center).AlignItems(ui.Center).IgnoreInput(true).Children(func() {
						noteText := ui.Text(c, i18n.Tr("请在转账的时候备注您的id，以便我们将您的id写在捐赠名单上")).
							Width(lay.innerW - 24).
							Font(textFamily60(i18n.Tr("请在转账的时候备注您的id，以便我们将您的id写在捐赠名单上"))).
							FontSize(clampSize60(12) * ts).FixedLineHeight(LineHeight(clampSize60(12) * ts)).
							FontWeight(600).TextColor(Col(roseAccent)).IgnoreInput(true)
						if ts <= 1.01 {
							noteText.SingleLine()
						}
					})

					// Side-by-side WeChat & Alipay QR cards
					bmps := sponsorBitmaps()
					renderQRCard := func(x float32, title, subtitle, chip string, brand uint32, bmp *ui.Bitmap) {
						cardBg := t.inset
						cardBorder := AlphaCol(brand, 0.30)
						pillBg := AlphaCol(brand, t.spec.SemTagBgAlpha())
						frameBorder := AlphaCol(0xCBD5E1, 0.7)
						if hc {
							cardBorder = Col(t.border)
							pillBg = Col(t.surface)
							frameBorder = Col(t.border)
						}
						ui.Box(c).Absolute().Left(x).Top(lay.qrY).Width(lay.qrCardW).Height(lay.qrH).Radius(16).
							Background(Col(cardBg)).Border(1, cardBorder).IgnoreInput(true).Children(func() {
							// Brand dot + title + subtitle
							ui.Box(c).Absolute().Left(14).Top(lay.qrTitleY + 5).Width(9).Height(9).Radius(4.5).
								Background(Col(brand)).IgnoreInput(true)
							label60(c, i18n.Tr(title), 29, lay.qrTitleY, 13.5, t.text, 700, max(float32(60), lay.qrCardW-lay.pillW-46))
							label60(c, i18n.Tr(subtitle), 29, lay.qrSubY, 11, t.secondary, 400, lay.qrCardW-44)

							// Brand pill
							pill := ui.Box(c).Absolute().Left(lay.qrCardW - lay.pillW - 14).Top(lay.qrTitleY).Width(lay.pillW).Height(lay.pillH).Radius(lay.pillH / 2).
								Background(pillBg).Justify(ui.Center).AlignItems(ui.Center).IgnoreInput(true)
							if hc {
								pill.Border(1, Col(t.border))
							}
							pill.Children(func() {
								ui.Text(c, chip).FontSize(10 * ts).FontWeight(600).TextColor(Col(brand)).IgnoreInput(true)
							})

							// Pure white QR backing frame (always #FFFFFF in light, dark, and HC modes)
							frameW := lay.qrCardW - 28
							ui.Box(c).Absolute().Left(14).Top(lay.frameY).Width(frameW).Height(lay.frameH).Radius(14).
								Background(Col(0xFFFFFF)).Border(1, frameBorder).IgnoreInput(true).Children(func() {
								if bmp != nil {
									pad := float32(10)
									ui.Image(c, bmp).Absolute().Left(pad).Top(pad).
										Width(max(float32(32), frameW-pad*2)).Height(max(float32(32), lay.frameH-pad*2)).
										Fit(ui.Contain).Label(i18n.Tr(title)).IgnoreInput(true)
								}
							})
						})
					}

					renderQRCard(lay.padX, "微信赞赏码", "打开微信扫一扫", "WeChat", wechatBrand, bmps[0])
					renderQRCard(lay.padX+lay.qrCardW+lay.qrGap, "支付宝收款码", "打开支付宝扫一扫", "Alipay", alipayBrand, bmps[1])

					// Donor wall / 捐赠名单 · 致谢墙
					wallBg := t.inset
					chipBg := AlphaCol(roseAccent, t.spec.SemTagBgAlpha())
					chipBorder := AlphaCol(roseAccent, 0.30)
					if hc {
						chipBg = Col(t.surface)
						chipBorder = Col(t.border)
					}
					ui.Box(c).Absolute().Left(lay.padX).Top(lay.wallY).Width(lay.innerW).Height(lay.wallH).Radius(14).
						Background(Col(wallBg)).Border(1, surfaceBorder).
						IgnoreInput(true).Children(func() {
						label60(c, i18n.Tr("捐赠名单 · 致谢墙"), 16, lay.wallTitleY, 13, t.text, 700, lay.innerW-32)
						label60(c, i18n.Tr("感谢以下朋友的赞助支持，你们的鼓励是点屿持续更新的最大动力"), 16, lay.wallSubY, 11, t.secondary, 400, lay.innerW-32)

						chipX := float32(16)
						chipY := lay.chipY
						for _, name := range sponsorWallNames {
							if chipX+lay.chipW > lay.innerW-16 && chipX > 16 {
								chipX = 16
								chipY += lay.chipH + 8
							}
							ui.Box(c).Absolute().Left(chipX).Top(chipY).Width(lay.chipW).Height(lay.chipH).Radius(lay.chipH/2).
								Background(chipBg).Border(1, chipBorder).
								Justify(ui.Center).AlignItems(ui.Center).IgnoreInput(true).Children(func() {
								ui.Text(c, name).FontSize(clampSize60(12) * ts).FontWeight(600).TextColor(Col(t.text)).IgnoreInput(true)
							})
							chipX += lay.chipW + 8
						}
					})
				})
			})
		})
	})
	if !open {
		a.closeSponsorDialog()
	}
}
