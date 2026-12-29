package ui

import (
	"bytes"
	"dotisle/settings/i18n"
	"image"
	"io"
	"os"
	"path/filepath"
	"strings"
	"time"
	"unicode"
	"unicode/utf8"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const appFolderPreviewPanicBackoff = 10 * time.Second

type appFolderEditor struct {
	items, previewed string
	loading          bool
	bitmaps          map[string]*ui.Bitmap
	failedItems      string
	retryAfter       time.Time
	previewErr       string
	gen              uint64
}

func (a *App) clearAppFolderPreviewCache() {
	if a.widgetEditor == nil {
		return
	}
	state := &a.widgetEditor.appFolder
	state.gen++
	state.bitmaps = nil
	state.previewed = ""
	state.loading = false
}

func appFolderConfigItems(config map[string]any) []string {
	if items, ok := config["items"].([]string); ok {
		return items
	}
	raw, _ := config["items"].([]any)
	items := make([]string, 0, len(raw))
	for _, item := range raw {
		if value, ok := item.(string); ok {
			items = append(items, value)
		}
	}
	return items
}

func parseAppFolderEditorItems(value string) ([]string, string) {
	if value == "" {
		return []string{}, ""
	}
	items := strings.Split(strings.ReplaceAll(value, "\r\n", "\n"), "\n")
	if len(items) > 16 {
		return nil, tr(i18n.KeyUiAppFolderEditorBfbf889d)
	}
	for _, item := range items {
		if len(item) > 1024 || strings.ContainsFunc(item, unicode.IsControl) {
			return nil, tr(i18n.KeyUiAppFolderEditor226e3809)
		}
	}
	return items, ""
}

func appFolderPreviewEntry(raw string) (name, icon string) {
	parts := strings.SplitN(strings.TrimSpace(raw), "|", 3)
	name = strings.TrimSpace(parts[0])
	if len(parts) == 1 {
		base := filepath.Base(name)
		if base != "." {
			name = strings.TrimSuffix(base, filepath.Ext(base))
		}
	}
	if len(parts) == 3 {
		icon = strings.TrimSpace(parts[2])
	}
	return name, icon
}

func readAppFolderPreviewBitmap(path string) *ui.Bitmap {
	file, err := os.Open(path)
	if err != nil {
		return nil
	}
	defer file.Close()
	const maxBytes = 16 << 20
	info, err := file.Stat()
	if err != nil || !info.Mode().IsRegular() || info.Size() > maxBytes {
		return nil
	}
	data, err := io.ReadAll(io.LimitReader(file, maxBytes+1))
	if err != nil || len(data) > maxBytes {
		return nil
	}
	cfg, format, err := image.DecodeConfig(bytes.NewReader(data))
	if err != nil || cfg.Width > 4096 || cfg.Height > 4096 || (format != "png" && format != "jpeg" && format != "bmp") {
		return nil
	}
	bitmap, err := ui.DecodeBitmapScaled(data, 128)
	if err != nil {
		return nil
	}
	return bitmap
}

func loadAppFolderPreviewBitmaps(items []string) map[string]*ui.Bitmap {
	bitmaps := map[string]*ui.Bitmap{}
	for _, item := range items {
		_, path := appFolderPreviewEntry(item)
		if _, known := bitmaps[path]; path != "" && !known {
			bitmaps[path] = readAppFolderPreviewBitmap(path)
		}
	}
	return bitmaps
}

func (a *App) triggerAppFolderPreviewLoad(state *appFolderEditor, items []string, now time.Time, load func([]string) map[string]*ui.Bitmap) bool {
	if state.items == state.previewed || state.loading {
		return false
	}
	if state.failedItems == state.items && now.Before(state.retryAfter) {
		return false
	}
	state.loading = true
	value := state.items
	gen := state.gen
	a.startAsync(func() {
		bitmaps := load(items)
		a.applyAsync(func() {
			if state.gen != gen {
				return
			}
			state.loading, state.previewed, state.bitmaps = false, value, bitmaps
			state.failedItems, state.retryAfter, state.previewErr = "", time.Time{}, ""
		})
	}, func(any) {
		if state.gen != gen {
			return
		}
		state.loading = false
		state.failedItems = value
		state.retryAfter = time.Now().Add(appFolderPreviewPanicBackoff)
		state.previewErr = tr(i18n.KeyUiAppFolderEditorB48e4203)
	})
	return true
}

func (a *App) appFolderEditorFields(p *Palette, e *widgetEditorState, y float32) {
	state := &e.appFolder
	s := &p.Scheme
	Label(tr(i18n.KeyUiAppFolderEditor7067c4a6), 28, y, 12, s.OnSurfaceVariant, true, 504)
	Label(tr(i18n.KeyUiAppFolderEditor1bba9b9c), 28, y+18, 11, s.OnSurfaceVariant, false, 504)
	field := ui.Box().Style(style.Position(style.Absolute), style.Left(28), style.Top(y+38), style.Width(504), style.Height(88))
	surfaceStyle(&field, p, s.Container, FieldRadius)
	itemsSig := ui.NewSignal(state.items)
	ui.Effect(func() { state.items = itemsSig.Get() })
	ui.TextAreaBase(itemsSig).
		MaxLength(16*1024+15).Style(style.Position(style.Absolute), style.Left(40), style.Top(y+46), style.Width(480), style.Height(72), style.Font(UIFont), style.FontSize(13), style.TextColor(Col(s.OnSurface)))

	items, _ := parseAppFolderEditorItems(state.items)
	items = items[:min(len(items), 9)]
	if a.Win != nil {
		a.triggerAppFolderPreviewLoad(state, items, time.Now(), loadAppFolderPreviewBitmaps)
	}
	x, previewY := float32(28), y+158
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for _, item := range items {
		if strings.TrimSpace(item) == "" {
			continue
		}
		name, path := appFolderPreviewEntry(item)
		if bitmap := state.bitmaps[path]; bitmap != nil && state.previewed == state.items {
			ui.Image(bitmap).Fit(ui.Contain).Style(style.Position(style.Absolute), style.Left(x), style.Top(previewY), style.Width(32), style.Height(32), style.Radius(7)).Label(name).IgnoreInput(true)
		} else {
			initial, _ := utf8.DecodeRuneInString(name)
			if name == "" {
				initial = 'A'
			} else if 'a' <= initial && initial <= 'z' {
				initial -= 'a' - 'A'
			}
			palette := [...]uint32{0x2563EB, 0x059669, 0xEA580C, 0xDB2777, 0x7C3AED, 0x0284C7}
			hash := uint(0)
			for _, b := range []byte(name) {
				hash = hash*31 + uint(b)
			}
			// TODO(mygo 1.0): .Background(Col(palette[hash%uint(len(palette))])) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(previewY), style.Width(32), style.Height(32), style.Radius(7), style.Background(Col(palette[hash%uint(len(palette))]))).IgnoreInput(true)
			CenteredText(string(initial), x, previewY, 32, 32, 14, 0xFFFFFF, true).Label(name).IgnoreInput(true)
		}
		x += 38
	}
	if x > 28 {
		hint := tr(i18n.KeyUiAppFolderEditorFf278675)
		hintColor := s.OnSurfaceVariant
		if state.previewErr != "" && state.failedItems == state.items {
			hint = state.previewErr
			hintColor = s.Error
		}
		Label(hint, 28, previewY-20, 11, hintColor, false, 504)
	}
}
