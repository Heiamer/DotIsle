package ui

import (
	"image"

	"github.com/egoist/mygo/ui"
)

// prepareFrostPixels 生成专辑封面的磨砂模糊层与主色种子，供动效预演与动态取色复用。
func prepareFrostPixels(src *image.NRGBA) (*image.NRGBA, uint32) {
	w, h := fitWithin(src.Rect.Dx(), src.Rect.Dy(), 512, 512)
	pixels := scaleNRGBA(src, w, h)
	seed := albumSeed(pixels)
	return frosted(pixels, 10, 1), seed
}

func frostPixels(src *image.NRGBA) (*ui.Bitmap, uint32) {
	blurred, seed := prepareFrostPixels(src)
	return ui.NewBitmap(blurred), seed
}

// albumSeed 取饱和度权重最高的色相簇，避免互补色平均成灰色。
func albumSeed(pixels *image.NRGBA) uint32 {
	var weights [36]float64
	var colors [36][3]float64
	for y := 0; y < pixels.Rect.Dy(); y += 4 {
		for x := 0; x < pixels.Rect.Dx(); x += 4 {
			p := pixels.NRGBAAt(x, y)
			hi, lo := max(p.R, p.G, p.B), min(p.R, p.G, p.B)
			if p.A < 128 || hi-lo < 20 || hi < 35 {
				continue
			}
			rgb := uint32(p.R)<<16 | uint32(p.G)<<8 | uint32(p.B)
			bucket := min(int(colorHue(rgb)/10), 35)
			weight := float64(hi-lo) / 255
			weights[bucket] += weight
			colors[bucket][0] += float64(p.R) * weight
			colors[bucket][1] += float64(p.G) * weight
			colors[bucket][2] += float64(p.B) * weight
		}
	}
	best := 0
	for i := range weights {
		if weights[i] > weights[best] {
			best = i
		}
	}
	if weights[best] == 0 {
		return 0x9abfe8
	}
	return uint32(colors[best][0]/weights[best])<<16 | uint32(colors[best][1]/weights[best])<<8 | uint32(colors[best][2]/weights[best])
}
