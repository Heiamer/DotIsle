// The music page (views.rs fn music) and its transport, at Original-theme geometry.
package ui

import (
	"dotisle/settings/island"
	"image"
	"os"
	"time"

	"github.com/egoist/mygo/ui"
)

// coverCacheMax is the longest side a cover is kept at. The largest place the
// control center shows it is a 300 DIP card, 600 pixels on a 200% display, so
// 1024 stays sharp there while a 3000×3000 cover no longer costs ~48 MB of
// pixels and halved levels.
const coverCacheMax = 1024

var coverCache = struct {
	path  string
	bmp   *ui.Bitmap
	frost *ui.Bitmap
	seed  uint32
	at    time.Time
}{}

// clearCoverCache drops the decoded cover and its frost, for when no cover
// should show: the island reports no track, or the file cannot be read.
func clearCoverCache() {
	coverCache.path, coverCache.bmp, coverCache.frost = "", nil, nil
	coverCache.seed = 0
}

// coverBitmap loads the island's cover preview, refreshed when the path changes.
func (a *App) coverBitmap() *ui.Bitmap {
	if a.State == nil {
		return nil
	}
	preview, _ := a.State["musicPreview"].(map[string]any)
	if preview == nil {
		clearCoverCache()
		return nil
	}
	path, _ := preview["coverPath"].(string)
	if path == "" {
		clearCoverCache()
		return nil
	}
	if coverCache.path == path && coverCache.bmp != nil {
		return coverCache.bmp
	}
	file, err := os.Open(path)
	if err != nil {
		clearCoverCache()
		return nil
	}
	defer file.Close()
	src, _, err := image.Decode(file)
	if err != nil {
		clearCoverCache()
		return nil
	}
	w, h := fitWithin(src.Bounds().Dx(), src.Bounds().Dy(), coverCacheMax, coverCacheMax)
	pixels := scaledImage(src, w, h)
	coverCache.path, coverCache.bmp, coverCache.at = path, ui.NewBitmap(pixels), time.Now()
	coverCache.frost, coverCache.seed = frostPixels(pixels)
	trimDecodedImageMemory()
	return coverCache.bmp
}

// stateFloat reads a nested numeric snapshot field.
func stateFloat(root map[string]any, path ...string) (float64, bool) {
	var cur any = root
	for i, key := range path {
		m, ok := cur.(map[string]any)
		if !ok {
			return 0, false
		}
		cur = m[key]
		if i == len(path)-1 {
			if f, ok := cur.(float64); ok {
				return f, true
			}
		}
	}
	return 0, false
}

func stateBool(root map[string]any, path ...string) bool {
	var cur any = root
	for i, key := range path {
		m, ok := cur.(map[string]any)
		if !ok {
			return false
		}
		cur = m[key]
		if i == len(path)-1 {
			b, _ := cur.(bool)
			return b
		}
	}
	return false
}

func stateString(root map[string]any, def string, path ...string) string {
	var cur any = root
	for i, key := range path {
		m, ok := cur.(map[string]any)
		if !ok {
			return def
		}
		cur = m[key]
		if i == len(path)-1 {
			if s, ok := cur.(string); ok && s != "" {
				return s
			}
		}
	}
	return def
}

// interpolatedPosition extrapolates the packet position while playing, like the
// island's PlaybackProgress, bounded to 0.35s of age.
func (a *App) interpolatedPosition() float64 {
	if a.State == nil {
		return 0
	}
	pos, ok := stateFloat(a.State, "position")
	if !ok {
		return 0
	}
	if !stateBool(a.State, "isPlaying") {
		return pos
	}
	age := time.Since(a.packetAt).Seconds()
	if age > 0.35 {
		age = 0.35
	}
	return pos + age
}

// mediaFraction is the seek slider fraction with duration guarding.
func (a *App) mediaFraction() (float64, float64) {
	if a.State == nil {
		return 0, 0
	}
	duration, _ := stateFloat(a.State, "duration")
	pos := a.interpolatedPosition()
	if duration <= 0 {
		return 0, duration
	}
	return clamp01(pos / duration), duration
}

// seekTo sends the absolute-second seek (model.rs seek: canSeek guard, media seek).
func (a *App) seekTo(fraction, duration float64) {
	if duration <= 0 || !stateBool(a.State, "canSeek") {
		return
	}
	a.command("media", map[string]any{"action": "seek", "seconds": fraction * duration})
}

// mediaCommand sends a transport action when a track is loaded.
func (a *App) mediaCommand(action string) {
	if a.State == nil || !stateBool(a.State, "isPlaying") && action == "toggle" {
		// toggle is always allowed; the island decides.
	}
	a.command("media", map[string]any{"action": action})
}

func itoa(v int) string {
	if v == 0 {
		return "0"
	}
	var buf [12]byte
	i := len(buf)
	for v > 0 {
		i--
		buf[i] = byte('0' + v%10)
		v /= 10
	}
	return string(buf[i:])
}

func equalFold(a, b string) bool {
	if len(a) != len(b) {
		return false
	}
	for i := 0; i < len(a); i++ {
		ca, cb := a[i], b[i]
		if ca >= 'A' && ca <= 'Z' {
			ca += 32
		}
		if cb >= 'A' && cb <= 'Z' {
			cb += 32
		}
		if ca != cb {
			return false
		}
	}
	return true
}

// keep the island import used (cover path reads run through the worker state).
var _ = island.Request
