// 图像缩放、高斯近似磨砂模糊与偏好配置持久化工具。
package ui

import (
	"image"
	"image/color"
	_ "image/gif"
	_ "image/jpeg"
	_ "image/png"
	"math"
	"path/filepath"

	"dotisle/settings/prefs"
	xdraw "golang.org/x/image/draw"
)

func scaledImage(src image.Image, w, h int) *image.NRGBA {
	if m, ok := src.(*image.NRGBA); ok && m.Rect.Min == (image.Point{}) {
		return scaleNRGBA(m, w, h)
	}
	if src.Bounds().Dx() == w && src.Bounds().Dy() == h {
		return toNRGBA(src)
	}
	dst := image.NewNRGBA(image.Rect(0, 0, w, h))
	xdraw.BiLinear.Scale(dst, dst.Bounds(), src, src.Bounds(), xdraw.Src, nil)
	return dst
}

// frosted 执行三遍可分离盒式模糊以近似高斯磨砂效果。
func frosted(src *image.NRGBA, blur, scale float64) *image.NRGBA {
	r := int(math.Round(blur * scale / 2))
	if r < 1 {
		r = 1
	}
	w, h := src.Rect.Dx(), src.Rect.Dy()
	if maxR := (w - 1) / 2; r > maxR {
		r = maxR
	}
	if maxR := (h - 1) / 2; r > maxR {
		r = maxR
	}
	if r < 1 {
		return src
	}
	dst := image.NewNRGBA(image.Rect(0, 0, w, h))
	copy(dst.Pix, src.Pix)
	tmp := make([]uint8, len(dst.Pix))
	for i := 0; i < 3; i++ {
		blurRows(dst.Pix, tmp, w, h, r)
		blurCols(dst.Pix, tmp, w, h, r)
	}
	return dst
}

func blurRows(pix, tmp []uint8, w, h, r int) {
	copy(tmp, pix)
	window := 2*r + 1
	for y := 0; y < h; y++ {
		row := y * w * 4
		for c := 0; c < 4; c++ {
			sum := 0
			for x := -r; x <= r; x++ {
				sum += int(tmp[row+clampIdx(x, w)*4+c])
			}
			for x := 0; x < w; x++ {
				pix[row+x*4+c] = uint8(sum / window)
				sum += int(tmp[row+clampIdx(x+r+1, w)*4+c])
				sum -= int(tmp[row+clampIdx(x-r, w)*4+c])
			}
		}
	}
}

func blurCols(pix, tmp []uint8, w, h, r int) {
	copy(tmp, pix)
	window := 2*r + 1
	for x := 0; x < w; x++ {
		col := x * 4
		stride := w * 4
		for c := 0; c < 4; c++ {
			sum := 0
			for y := -r; y <= r; y++ {
				sum += int(tmp[clampIdx(y, h)*stride+col+c])
			}
			for y := 0; y < h; y++ {
				pix[y*stride+col+c] = uint8(sum / window)
				sum += int(tmp[clampIdx(y+r+1, h)*stride+col+c])
				sum -= int(tmp[clampIdx(y-r, h)*stride+col+c])
			}
		}
	}
}

func clampIdx(v, n int) int {
	if v < 0 {
		return 0
	}
	if v >= n {
		return n - 1
	}
	return v
}

func fitWithin(w, h, mw, mh int) (int, int) {
	if w <= 0 || h <= 0 {
		return w, h
	}
	sw := float64(mw) / float64(w)
	sh := float64(mh) / float64(h)
	s := sw
	if sh < s {
		s = sh
	}
	if s >= 1 {
		return w, h
	}
	nw := max(1, int(math.Round(float64(w)*s)))
	nh := max(1, int(math.Round(float64(h)*s)))
	return nw, nh
}

func toNRGBA(img image.Image) *image.NRGBA {
	switch m := img.(type) {
	case *image.NRGBA:
		return m
	case *image.RGBA:
		b := m.Bounds()
		dst := image.NewNRGBA(image.Rect(0, 0, b.Dx(), b.Dy()))
		for y := 0; y < b.Dy(); y++ {
			i := m.PixOffset(b.Min.X, b.Min.Y+y)
			o := dst.PixOffset(0, y)
			for x := 0; x < b.Dx(); x++ {
				a := uint32(m.Pix[i+3])
				if a == 0 || a == 255 {
					dst.Pix[o], dst.Pix[o+1], dst.Pix[o+2], dst.Pix[o+3] = m.Pix[i], m.Pix[i+1], m.Pix[i+2], m.Pix[i+3]
				} else {
					dst.Pix[o] = uint8(uint32(m.Pix[i]) * 255 / a)
					dst.Pix[o+1] = uint8(uint32(m.Pix[i+1]) * 255 / a)
					dst.Pix[o+2] = uint8(uint32(m.Pix[i+2]) * 255 / a)
					dst.Pix[o+3] = uint8(a)
				}
				i += 4
				o += 4
			}
		}
		return dst
	}
	b := img.Bounds()
	dst := image.NewNRGBA(image.Rect(0, 0, b.Dx(), b.Dy()))
	for y := 0; y < b.Dy(); y++ {
		for x := 0; x < b.Dx(); x++ {
			c := color.NRGBAModel.Convert(img.At(b.Min.X+x, b.Min.Y+y)).(color.NRGBA)
			o := dst.PixOffset(x, y)
			dst.Pix[o], dst.Pix[o+1], dst.Pix[o+2], dst.Pix[o+3] = c.R, c.G, c.B, c.A
		}
	}
	return dst
}

func scaleNRGBA(src *image.NRGBA, w, h int) *image.NRGBA {
	sw, sh := src.Rect.Dx(), src.Rect.Dy()
	if w == sw && h == sh {
		return src
	}
	dst := image.NewNRGBA(image.Rect(0, 0, w, h))
	sx, sy := float64(sw)/float64(w), float64(sh)/float64(h)
	for y := 0; y < h; y++ {
		fy := (float64(y)+0.5)*sy - 0.5
		y0 := clampIdx(int(math.Floor(fy)), sh)
		y1 := clampIdx(y0+1, sh)
		wy := fy - math.Floor(fy)
		for x := 0; x < w; x++ {
			fx := (float64(x)+0.5)*sx - 0.5
			x0 := clampIdx(int(math.Floor(fx)), sw)
			x1 := clampIdx(x0+1, sw)
			wx := fx - math.Floor(fx)
			i00, i10 := src.PixOffset(x0, y0), src.PixOffset(x1, y0)
			i01, i11 := src.PixOffset(x0, y1), src.PixOffset(x1, y1)
			o := dst.PixOffset(x, y)
			for c := 0; c < 4; c++ {
				top := float64(src.Pix[i00+c])*(1-wx) + float64(src.Pix[i10+c])*wx
				bot := float64(src.Pix[i01+c])*(1-wx) + float64(src.Pix[i11+c])*wx
				dst.Pix[o+c] = uint8(math.Round(top*(1-wy) + bot*wy))
			}
		}
	}
	return dst
}

func (a *App) savePrefsErr() error {
	if a.PrefsReadOnly {
		if a.PrefsLoadErr != nil {
			return a.PrefsLoadErr
		}
		return prefs.ErrPrefs("偏好文件异常，原文件已保留（只读保护）")
	}
	prefsPath, _, _ := prefs.Paths(a.Data)
	if a.Connected {
		return prefs.SavePreferenceMirror(prefsPath, &a.Prefs)
	}
	settingsPath := filepath.Join(a.Data, "settings.json")
	if err := prefs.CheckWritable(settingsPath); err != nil {
		return err
	}
	settings, err := prefs.LoadSettingsMap(a.Data)
	if err != nil {
		return err
	}
	settings = prefs.SyncPreferencesToSettings(a.Prefs, settings)
	if err := prefs.SaveSyncedDualStore(a.Data, a.Prefs, settings); err != nil {
		return err
	}
	a.setStateSettings(settings)
	return nil
}
