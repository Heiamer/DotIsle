// 全屏字符拼字 → 原生 Rossela 字标变身开屏动画（1:1 复刻 dotisle (1).html 1.40s 4 拍动效）。
package ui

import (
	"dotisle/settings/i18n"
	"math"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const (
	matrixOpeningDuration = 1.40 // 1.40s 总时长
	matrixViewBoxX        = -20.0
	matrixViewBoxY        = -16.0
	matrixViewBoxW        = 368.0
	matrixViewBoxH        = 197.8876
)

type glyphAABB struct {
	minX, minY, maxX, maxY float64
}

type openingMatrixCache struct {
	w, h        int
	cell        float64
	cols, rows  int
	offsetX     float64
	offsetY     float64
	tx, ty      float64
	scale       float64
	inside      []bool
	seeds       []float64
	bgCharIndex []uint8
}

// 预计算每个轮廓的 AABB，加速 5 点超采样掩码构建（95%+ 背景格点 O(1) 跳过）。
var wordmarkAABBs []glyphAABB

func ensureWordmarkAABBs() {
	wordmarkBuild()
	if len(wordmarkAABBs) == len(wordmarkContours) {
		return
	}
	wordmarkAABBs = make([]glyphAABB, len(wordmarkContours))
	for i, contours := range wordmarkContours {
		first := true
		var box glyphAABB
		for _, pts := range contours {
			for _, pt := range pts {
				if first {
					box = glyphAABB{pt.x, pt.y, pt.x, pt.y}
					first = false
					continue
				}
				if pt.x < box.minX {
					box.minX = pt.x
				}
				if pt.x > box.maxX {
					box.maxX = pt.x
				}
				if pt.y < box.minY {
					box.minY = pt.y
				}
				if pt.y > box.maxY {
					box.maxY = pt.y
				}
			}
		}
		wordmarkAABBs[i] = box
	}
}

func matrixHash(c, r int) float64 {
	x := math.Sin(float64(c)*127.1+float64(r)*311.7) * 43758.5453123
	return x - math.Floor(x)
}

func matrixEaseInOutCubic(x float64) float64 {
	x = clampF64(x, 0, 1)
	if x < 0.5 {
		return 4 * x * x * x
	}
	t := -2*x + 2
	return 1 - (t*t*t)/2
}

// pointInWordmarkSvg 判断 SVG 坐标系中的点是否位于 Rossela 字标内部（非零环绕/奇偶规则）。
func pointInWordmarkSvg(sx, sy float64) bool {
	for i, contours := range wordmarkContours {
		box := wordmarkAABBs[i]
		if sx < box.minX || sx > box.maxX || sy < box.minY || sy > box.maxY {
			continue
		}
		inside := false
		for _, pts := range contours {
			n := len(pts)
			if n < 3 {
				continue
			}
			j := n - 1
			for k := 0; k < n; k++ {
				xi, yi := pts[k].x, pts[k].y
				xj, yj := pts[j].x, pts[j].y
				if ((yi > sy) != (yj > sy)) && (sx < (xj-xi)*(sy-yi)/(yj-yi)+xi) {
					inside = !inside
				}
				j = k
			}
		}
		if inside {
			return true
		}
	}
	return false
}

// buildOpeningMatrixCache 为当前窗口尺寸构建 5 点超采样字符矩阵掩码并缓存（尺寸不变时零重复计算）。
func (a *App) buildOpeningMatrixCache(w, h float32) *openingMatrixCache {
	wi, hi := int(math.Round(float64(w))), int(math.Round(float64(h)))
	if wi < 1 {
		wi = 1
	}
	if hi < 1 {
		hi = 1
	}
	if a.openingMatrix != nil && a.openingMatrix.w == wi && a.openingMatrix.h == hi {
		return a.openingMatrix
	}

	ensureWordmarkAABBs()

	wf, hf := float64(wi), float64(hi)
	aspect := matrixViewBoxW / matrixViewBoxH
	drawW := math.Min(wf*0.62, 460.0)
	drawH := drawW / aspect
	maxH := hf * 0.66
	if drawH > maxH {
		drawH = maxH
		drawW = drawH * aspect
	}
	scale := drawW / matrixViewBoxW
	x := (wf - drawW) / 2.0
	y := (hf - drawH) / 2.0
	tx := x - matrixViewBoxX*scale
	ty := y - matrixViewBoxY*scale

	cell := 6.0
	if wi < 520 {
		cell = 5.0
	}
	cols := int(math.Floor(wf / cell))
	rows := int(math.Floor(hf / cell))
	if cols < 1 {
		cols = 1
	}
	if rows < 1 {
		rows = 1
	}
	offsetX := (wf - float64(cols)*cell) / 2.0
	offsetY := (hf - float64(rows)*cell) / 2.0

	total := cols * rows
	inside := make([]bool, total)
	seeds := make([]float64, total)
	bgIdx := make([]uint8, total)

	invScale := 1.0 / scale
	dSvg := (cell * 0.28) * invScale

	// 对齐 dotisle (1).html 的 BG_CHARS = ['·','·','·','+',':','·','·','-']
	// 0='·', 1='+', 2=':', 3='-'
	bgTable := [8]uint8{0, 0, 0, 1, 2, 0, 0, 3}

	for r := 0; r < rows; r++ {
		cy := offsetY + (float64(r)+0.5)*cell
		sy := (cy - ty) * invScale
		rowOff := r * cols
		inYBand := sy >= -8.0 && sy <= 180.0
		for c := 0; c < cols; c++ {
			idx := rowOff + c
			seed := matrixHash(c, r)
			seeds[idx] = seed
			bgIdx[idx] = bgTable[int(seed*8.0)&7]

			if !inYBand {
				continue
			}
			cx := offsetX + (float64(c)+0.5)*cell
			sx := (cx - tx) * invScale
			if sx < -8.0 || sx > 340.0 {
				continue
			}
			// 5 点超采样（中心 + 4 角），保留 Rossela 细笔画与镂空
			hits := 0
			if pointInWordmarkSvg(sx, sy) {
				hits++
			}
			if pointInWordmarkSvg(sx-dSvg, sy-dSvg) {
				hits++
			}
			if pointInWordmarkSvg(sx+dSvg, sy-dSvg) {
				hits++
			}
			if pointInWordmarkSvg(sx-dSvg, sy+dSvg) {
				hits++
			}
			if pointInWordmarkSvg(sx+dSvg, sy+dSvg) {
				hits++
			}
			// 5 点中命中 >= 2（0.40 > 0.32）判定为字标内部
			inside[idx] = hits >= 2
		}
	}

	cache := &openingMatrixCache{
		w:           wi,
		h:           hi,
		cell:        cell,
		cols:        cols,
		rows:        rows,
		offsetX:     offsetX,
		offsetY:     offsetY,
		tx:          tx,
		ty:          ty,
		scale:       scale,
		inside:      inside,
		seeds:       seeds,
		bgCharIndex: bgIdx,
	}
	a.openingMatrix = cache
	return cache
}

// drawMatrixBgGlyph 用极速微几何绘制背景字符（0='·', 1='+', 2=':', 3='-'）。
func drawMatrixBgGlyph(pc *ui.Painter, kind uint8, cx, cy, cell float32, col style.Color) {
	switch kind {
	case 0: // '·'
		s := max(float32(1.2), cell*0.22)
		pc.Fill(ui.Rect{X: cx - s*0.5, Y: cy - s*0.5, W: s, H: s}, col, 0)
	case 1: // '+'
		th := max(float32(1.0), cell*0.16)
		ln := cell * 0.54
		pc.Fill(ui.Rect{X: cx - ln*0.5, Y: cy - th*0.5, W: ln, H: th}, col, 0)
		pc.Fill(ui.Rect{X: cx - th*0.5, Y: cy - ln*0.5, W: th, H: ln}, col, 0)
	case 2: // ':'
		s := max(float32(1.1), cell*0.20)
		gap := cell * 0.22
		pc.Fill(ui.Rect{X: cx - s*0.5, Y: cy - gap - s*0.5, W: s, H: s}, col, 0)
		pc.Fill(ui.Rect{X: cx - s*0.5, Y: cy + gap - s*0.5, W: s, H: s}, col, 0)
	default: // '-'
		th := max(float32(1.0), cell*0.16)
		ln := cell * 0.48
		pc.Fill(ui.Rect{X: cx - ln*0.5, Y: cy - th*0.5, W: ln, H: th}, col, 0)
	}
}

// drawMatrixScrambleGlyph 绘制解码波跳变字符（0='#', 1='D', 2='□', 3='▲', 4=':', 5='+', 6='·'）。
func drawMatrixScrambleGlyph(pc *ui.Painter, kind int, cx, cy, cell float32, col style.Color) {
	switch kind {
	case 0: // '#'
		th := max(float32(0.9), cell*0.14)
		ln := cell * 0.68
		off := cell * 0.16
		pc.Fill(ui.Rect{X: cx - off - th*0.5, Y: cy - ln*0.5, W: th, H: ln}, col, 0)
		pc.Fill(ui.Rect{X: cx + off - th*0.5, Y: cy - ln*0.5, W: th, H: ln}, col, 0)
		pc.Fill(ui.Rect{X: cx - ln*0.5, Y: cy - off - th*0.5, W: ln, H: th}, col, 0)
		pc.Fill(ui.Rect{X: cx - ln*0.5, Y: cy + off - th*0.5, W: ln, H: th}, col, 0)
	case 1: // 'D'
		th := max(float32(1.0), cell*0.18)
		s := cell * 0.64
		x0, y0 := cx-s*0.5, cy-s*0.5
		pc.Fill(ui.Rect{X: x0, Y: y0, W: th, H: s}, col, 0)
		pc.Fill(ui.Rect{X: x0, Y: y0, W: s * 0.78, H: th}, col, 0)
		pc.Fill(ui.Rect{X: x0, Y: y0 + s - th, W: s * 0.78, H: th}, col, 0)
		pc.Fill(ui.Rect{X: x0 + s - th, Y: y0 + th, W: th, H: s - th*2}, col, 0)
	case 2: // '□'
		th := max(float32(1.0), cell*0.16)
		s := cell * 0.66
		x0, y0 := cx-s*0.5, cy-s*0.5
		pc.Fill(ui.Rect{X: x0, Y: y0, W: s, H: th}, col, 0)
		pc.Fill(ui.Rect{X: x0, Y: y0 + s - th, W: s, H: th}, col, 0)
		pc.Fill(ui.Rect{X: x0, Y: y0, W: th, H: s}, col, 0)
		pc.Fill(ui.Rect{X: x0 + s - th, Y: y0, W: th, H: s}, col, 0)
	case 3: // '▲'
		s := cell * 0.34
		var p ui.Path
		p.MoveTo(cx, cy-s)
		p.LineTo(cx+s, cy+s)
		p.LineTo(cx-s, cy+s)
		p.Close()
		pc.FillPath(&p, col)
	case 4:
		drawMatrixBgGlyph(pc, 2, cx, cy, cell, col)
	case 5:
		drawMatrixBgGlyph(pc, 1, cx, cy, cell, col)
	default:
		drawMatrixBgGlyph(pc, 0, cx, cy, cell, col)
	}
}

// paintMatrixOpening 绘制全屏字符拼字 → 原生 Rossela 字标变身开屏动画（严格对齐 dotisle (1).html）。
func (a *App) paintMatrixOpening(w, h float32, elapsed float64, reduced bool) {
	if w <= 0 || h <= 0 {
		return
	}
	dark := a.Palette.Dark
	logoRGB := uint32(0x191919)
	bgInkRGB := uint32(0x0F172A)
	bgInkAlpha := 0.20
	if dark {
		logoRGB = 0xF7F7F8
		bgInkRGB = 0xF3F4F6
		bgInkAlpha = 0.22
	}
	accentRGB := a.Palette.Scheme.Primary

	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if reduced || a.Palette.HighContrast {
		cache := a.buildOpeningMatrixCache(w, h)
		_, globalAlpha := sigInk(elapsed, true)
		if globalAlpha <= 0.002 {
			return
		}
		ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(w), style.Height(h)).Label(tr(i18n.KeyUiSignature6c5b7e9c)).IgnoreInput(true).
			Draw(func(pc *ui.Painter, _ ui.Rect) {
				tr := func(pt sigPoint) (float32, float32) {
					return float32(cache.tx + pt.x*cache.scale), float32(cache.ty + pt.y*cache.scale)
				}
				col := AlphaCol(logoRGB, globalAlpha)
				for _, outline := range wordmarkContours {
					pc.FillPath(sigPathPoly(outline, tr), col)
				}
			})
		return
	}

	cache := a.buildOpeningMatrixCache(w, h)
	t := clampF64(elapsed/(matrixOpeningDuration*sigSlow()), 0, 1)

	// 4 拍时间轴：
	// 0.00 - 0.40: 左到右解码波拼字
	// 0.40 - 0.53: 字符矩阵定格（180ms）
	// 0.53 - 0.74: 原地交叉淡入变身锋利矢量 Rossela 字标
	// 0.74 - 0.84: 原生矢量定格
	// 0.84 - 1.00: 干净淡出
	lockStep := clampF64(t/0.40, 0, 1)
	morphRaw := clampF64((t-0.53)/0.21, 0, 1)
	morph := matrixEaseInOutCubic(morphRaw)
	exitStep := clampF64((t-0.84)/0.16, 0, 1)
	globalAlpha := 1.0 - exitStep

	glyphAlpha := (1.0 - morph) * globalAlpha
	vectorAlpha := morph * globalAlpha

	ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(w), style.Height(h)).Label(tr(i18n.KeyUiSignature6c5b7e9c)).IgnoreInput(true).
		Draw(func(pc *ui.Painter, _ ui.Rect) {
			// Layer 1: 全屏均匀字符矩阵 + 锐利方格拼出 Rossela 字标
			if glyphAlpha > 0.002 {
				cellF := float32(cache.cell)
				pad := max(float32(0.7), cellF*0.14)
				blockSize := cellF - pad*2
				bgCol := AlphaCol(bgInkRGB, bgInkAlpha*glyphAlpha)
				logoCol := AlphaCol(logoRGB, glyphAlpha)
				accentCol := AlphaCol(accentRGB, glyphAlpha)
				invW := 1.0 / float64(cache.w)

				for r := 0; r < cache.rows; r++ {
					cy := float32(cache.offsetY + (float64(r)+0.5)*cache.cell)
					cellTop := float32(cache.offsetY + float64(r)*cache.cell + float64(pad))
					rowOff := r * cache.cols
					for col := 0; col < cache.cols; col++ {
						idx := rowOff + col
						cxF := cache.offsetX + (float64(col)+0.5)*cache.cell
						cx := float32(cxF)
						nx := cxF * invW
						seed := cache.seeds[idx]
						revealThreshold := nx*0.72 + seed*0.28
						isLocked := lockStep >= revealThreshold
						isScrambling := !isLocked && lockStep > revealThreshold-0.18
						inside := cache.inside[idx]

						if inside && isLocked {
							cellLeft := float32(cache.offsetX + float64(col)*cache.cell + float64(pad))
							pc.Fill(ui.Rect{X: cellLeft, Y: cellTop, W: blockSize, H: blockSize}, logoCol, 0)
						} else if isScrambling {
							frameBucket := int(math.Floor(t*28.0 + seed*10.0))
							scIdx := (frameBucket + col + r) % 7
							if scIdx < 0 {
								scIdx += 7
							}
							if inside {
								drawMatrixScrambleGlyph(pc, scIdx, cx, cy, cellF, accentCol)
							} else {
								drawMatrixScrambleGlyph(pc, scIdx, cx, cy, cellF, bgCol)
							}
						} else {
							drawMatrixBgGlyph(pc, cache.bgCharIndex[idx], cx, cy, cellF, bgCol)
						}
					}
				}
			}

			// Layer 2: 在完全相同的 targetRect 上原地变身为锋利矢量 Rossela 字标
			if vectorAlpha > 0.002 {
				tr := func(pt sigPoint) (float32, float32) {
					return float32(cache.tx + pt.x*cache.scale), float32(cache.ty + pt.y*cache.scale)
				}
				vecCol := AlphaCol(logoRGB, vectorAlpha)
				for _, outline := range wordmarkContours {
					pc.FillPath(sigPathPoly(outline, tr), vecCol)
				}
			}
		})
}
