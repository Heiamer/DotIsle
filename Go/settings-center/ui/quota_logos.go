package ui

import (
	"bytes"
	_ "embed"
	"image"
	"image/draw"
	"image/png"
	"strings"
	"sync"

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

func quotaLogo(c *ui.Context, dark bool, x, y, size float32, provider string) {
	pair, ok := quotaLogos()[strings.ToLower(strings.TrimSpace(provider))]
	if !ok {
		pair = quotaLogos()["custom"]
	}
	index := 0
	if dark {
		index = 1
	}
	if icon := pair[index]; icon != nil {
		ui.Image(c, icon).Absolute().Left(x).Top(y).Width(size).Height(size).Fit(ui.Contain).IgnoreInput(true)
	}
}
