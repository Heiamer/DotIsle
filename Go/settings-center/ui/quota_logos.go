package ui

import (
	"bytes"
	_ "embed"
	"image"
	"image/draw"
	"image/png"
	"strings"
	"sync"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// Each line lists the provider IDs for one row, light then dark.
//
//go:embed quota_logos/providers.txt
var quotaProviders string

//go:embed quota_logos/brands.png
var quotaPNG []byte

var quotaLogos = sync.OnceValue(func() map[string][2]*ui.Bitmap {
	rows := strings.Split(strings.TrimSpace(quotaProviders), "\n")
	atlas, err := png.Decode(bytes.NewReader(quotaPNG))
	if err != nil {
		return nil
	}
	cell := atlas.Bounds().Dx() / 2
	if atlas.Bounds().Dy() != cell*len(rows) {
		return nil
	}
	logos := make(map[string][2]*ui.Bitmap)
	for i, row := range rows {
		var pair [2]*ui.Bitmap
		for j := range pair {
			tile := image.NewRGBA(image.Rect(0, 0, cell, cell))
			draw.Draw(tile, tile.Bounds(), atlas, image.Pt(j*cell, i*cell), draw.Src)
			pair[j] = ui.NewBitmap(tile)
		}
		for _, id := range strings.Fields(row) {
			logos[id] = pair
		}
	}
	return logos
})

func quotaLogo(dark bool, x, y, size float32, provider string) {
	pair, ok := quotaLogos()[strings.ToLower(strings.TrimSpace(provider))]
	if !ok {
		pair = quotaLogos()["custom"]
	}
	index := 0
	if dark {
		index = 1
	}
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if icon := pair[index]; icon != nil {
		name := strings.TrimSpace(provider)
		if name == "" {
			name = "自定义服务商"
		}
		ui.Image(icon).Fit(ui.Contain).Label(name+" 标志").Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(size), s.Height(size)).IgnoreInput(true)
	}
}
