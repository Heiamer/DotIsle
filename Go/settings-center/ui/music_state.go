// 音乐快照读取、封面异步缓存与媒体播控辅助方法。
package ui

import (
	"bytes"
	"errors"
	"image"
	"io"
	"os"
	"sync"
	"time"

	"github.com/egoist/mygo"
	"github.com/egoist/mygo/ui"
)

const (
	coverCacheMax            = 1024
	coverNegativeRetryWindow = time.Second
	coverMaxFileBytes        = 32 << 20 // 32 MiB
	coverMaxDecodeDim        = 8192
	coverMaxDecodePixels     = 32 << 20
)

type coverFailureKind uint8

const (
	coverFailureNone coverFailureKind = iota
	coverFailureMissing
	coverFailureTransientIO
	coverFailureCorrupt
)

var (
	coverCacheMu sync.Mutex
	coverCache   = struct {
		path          string
		reqPath       string
		gen           uint64
		inFlight      bool
		refreshApp    *App
		bmp           *ui.Bitmap
		frost         *ui.Bitmap
		seed          uint32
		at            time.Time
		failedKind    coverFailureKind
		failedPath    string
		failedSize    int64
		failedModTime time.Time
		nextRetryAt   time.Time
	}{}

	coverRunOnMain     = mygo.RunOnMain
	coverNow           = time.Now
	coverStatFile      = os.Stat
	coverOpenFile      = os.Open
	coverReadAll       = io.ReadAll
	coverDecodeImage   = image.Decode
	coverNotifyRefresh = func(a *App) {
		if a != nil {
			a.Refresh()
		}
	}
)

type coverDecodeResult struct {
	ok          bool
	coverPixels *image.NRGBA
	frostPixels *image.NRGBA
	seed        uint32
	failure     coverFailureKind
	size        int64
	modTime     time.Time
}

func coverFrostBitmap() *ui.Bitmap {
	coverCacheMu.Lock()
	defer coverCacheMu.Unlock()
	return coverCache.frost
}

func coverSeedColor() uint32 {
	coverCacheMu.Lock()
	defer coverCacheMu.Unlock()
	return coverCache.seed
}

func cachedCoverSeed(state map[string]any) uint32 {
	if state == nil {
		return 0
	}
	preview, _ := state["musicPreview"].(map[string]any)
	if preview == nil {
		return 0
	}
	path, _ := preview["coverPath"].(string)
	if path == "" {
		return 0
	}
	coverCacheMu.Lock()
	defer coverCacheMu.Unlock()
	if coverCache.path == path && coverCache.bmp != nil {
		return coverCache.seed
	}
	return 0
}

func (a *App) coverSeedIfLoaded() uint32 {
	if a.coverBitmap() == nil {
		return 0
	}
	return coverSeedColor()
}

func clearCoverCache() {
	coverCacheMu.Lock()
	if coverCache.path != "" || coverCache.reqPath != "" || coverCache.bmp != nil ||
		coverCache.frost != nil || coverCache.seed != 0 || coverCache.inFlight ||
		coverCache.failedKind != coverFailureNone || coverCache.refreshApp != nil {
		coverCache.gen++
	}
	coverCache.path, coverCache.reqPath = "", ""
	coverCache.bmp, coverCache.frost = nil, nil
	coverCache.seed = 0
	coverCache.inFlight = false
	coverCache.refreshApp = nil
	coverCache.failedKind = coverFailureNone
	coverCache.failedPath = ""
	coverCache.failedSize = 0
	coverCache.failedModTime = time.Time{}
	coverCache.nextRetryAt = time.Time{}
	coverCacheMu.Unlock()
}

func coverDimensionsAllowed(w, h int) bool {
	if w <= 0 || h <= 0 {
		return false
	}
	if w > coverMaxDecodeDim || h > coverMaxDecodeDim {
		return false
	}
	return int64(w)*int64(h) <= coverMaxDecodePixels
}

func decodeCoverAsync(path string, prevFailure coverFailureKind, prevSize int64, prevModTime time.Time) coverDecodeResult {
	info, err := coverStatFile(path)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return coverDecodeResult{failure: coverFailureMissing}
		}
		return coverDecodeResult{failure: coverFailureTransientIO}
	}
	size := info.Size()
	modTime := info.ModTime()
	if prevFailure == coverFailureCorrupt && size == prevSize && modTime.Equal(prevModTime) {
		return coverDecodeResult{failure: coverFailureCorrupt, size: size, modTime: modTime}
	}
	if size > coverMaxFileBytes {
		return coverDecodeResult{failure: coverFailureCorrupt, size: size, modTime: modTime}
	}
	file, err := coverOpenFile(path)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return coverDecodeResult{failure: coverFailureMissing}
		}
		return coverDecodeResult{failure: coverFailureTransientIO}
	}
	data, err := coverReadAll(io.LimitReader(file, coverMaxFileBytes+1))
	_ = file.Close()
	if err != nil {
		return coverDecodeResult{failure: coverFailureTransientIO}
	}
	if int64(len(data)) > coverMaxFileBytes {
		return coverDecodeResult{failure: coverFailureCorrupt, size: size, modTime: modTime}
	}
	cfg, _, err := image.DecodeConfig(bytes.NewReader(data))
	if err != nil || !coverDimensionsAllowed(cfg.Width, cfg.Height) {
		return coverDecodeResult{failure: coverFailureCorrupt, size: size, modTime: modTime}
	}
	src, _, err := coverDecodeImage(bytes.NewReader(data))
	if err != nil {
		return coverDecodeResult{failure: coverFailureCorrupt, size: size, modTime: modTime}
	}
	if !coverDimensionsAllowed(src.Bounds().Dx(), src.Bounds().Dy()) {
		return coverDecodeResult{failure: coverFailureCorrupt, size: size, modTime: modTime}
	}
	w, h := fitWithin(src.Bounds().Dx(), src.Bounds().Dy(), coverCacheMax, coverCacheMax)
	if w <= 0 || h <= 0 {
		return coverDecodeResult{failure: coverFailureCorrupt, size: size, modTime: modTime}
	}
	pixels := scaledImage(src, w, h)
	frostPixels, seed := prepareFrostPixels(pixels)
	return coverDecodeResult{
		ok:          true,
		coverPixels: pixels,
		frostPixels: frostPixels,
		seed:        seed,
		size:        size,
		modTime:     modTime,
	}
}

func (a *App) coverBitmap() *ui.Bitmap {
	if a == nil || a.State == nil || a.isCenterHidden() {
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

	now := coverNow()

	coverCacheMu.Lock()
	if coverCache.path == path && coverCache.bmp != nil {
		bmp := coverCache.bmp
		coverCacheMu.Unlock()
		return bmp
	}
	if coverCache.inFlight && coverCache.reqPath == path {
		if a.Win != nil || coverCache.refreshApp == nil {
			coverCache.refreshApp = a
		}
		coverCacheMu.Unlock()
		return nil
	}
	if coverCache.failedKind != coverFailureNone && coverCache.failedPath == path && now.Before(coverCache.nextRetryAt) {
		coverCacheMu.Unlock()
		return nil
	}

	prevFailed := coverCache.failedKind != coverFailureNone && coverCache.failedPath == path
	prevFailure := coverFailureNone
	if prevFailed {
		prevFailure = coverCache.failedKind
	}
	prevSize := coverCache.failedSize
	prevModTime := coverCache.failedModTime

	coverCache.gen++
	gen := coverCache.gen
	coverCache.path = ""
	coverCache.bmp = nil
	coverCache.frost = nil
	coverCache.seed = 0
	coverCache.reqPath = path
	coverCache.inFlight = true
	if a.Win != nil || coverCache.refreshApp == nil || coverCache.refreshApp.Win == nil {
		coverCache.refreshApp = a
	}
	if !prevFailed {
		coverCache.failedKind = coverFailureNone
		coverCache.failedPath = ""
		coverCache.failedSize = 0
		coverCache.failedModTime = time.Time{}
		coverCache.nextRetryAt = time.Time{}
	}
	coverCacheMu.Unlock()

	a.startAsync(func() {
		res := decodeCoverAsync(path, prevFailure, prevSize, prevModTime)
		coverRunOnMain(func() {
			var refreshApp *App
			coverCacheMu.Lock()
			if coverCache.gen != gen || coverCache.reqPath != path {
				coverCacheMu.Unlock()
				return
			}
			coverCache.inFlight = false
			if res.ok && coverCache.refreshApp != nil && coverCache.refreshApp.isCenterHidden() {
				coverCache.refreshApp = nil
				coverCacheMu.Unlock()
				return
			}
			if res.ok {
				coverCache.path = path
				coverCache.bmp = ui.NewBitmap(res.coverPixels)
				coverCache.frost = ui.NewBitmap(res.frostPixels)
				coverCache.seed = res.seed
				coverCache.at = coverNow()
				coverCache.failedKind = coverFailureNone
				coverCache.failedPath = ""
				coverCache.failedSize = 0
				coverCache.failedModTime = time.Time{}
				coverCache.nextRetryAt = time.Time{}
				refreshApp = coverCache.refreshApp
				coverCache.refreshApp = nil
				coverCacheMu.Unlock()
				trimDecodedImageMemory()
				coverNotifyRefresh(refreshApp)
				return
			}
			coverCache.path = ""
			coverCache.bmp = nil
			coverCache.frost = nil
			coverCache.seed = 0
			if res.failure == coverFailureNone {
				res.failure = coverFailureTransientIO
			}
			coverCache.failedKind = res.failure
			coverCache.failedPath = path
			if res.failure == coverFailureCorrupt {
				coverCache.failedSize = res.size
				coverCache.failedModTime = res.modTime
			} else {
				coverCache.failedSize = 0
				coverCache.failedModTime = time.Time{}
			}
			coverCache.nextRetryAt = coverNow().Add(coverNegativeRetryWindow)
			coverCache.refreshApp = nil
			coverCacheMu.Unlock()
		})
	})
	return nil
}

// stateFloat 读取嵌套数值字段。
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

// The settings pipe exposes title/artist/position/duration at the top level.
// Lyric data lives in musicPreview.lyricFrame, not the backend's raw snapshot.
func (a *App) hasTrack() bool {
	return stateString(a.State, "", "title") != ""
}

func (a *App) lyricFrame() map[string]any {
	preview, _ := a.State["musicPreview"].(map[string]any)
	frame, _ := preview["lyricFrame"].(map[string]any)
	return frame
}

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

func (a *App) seekTo(fraction, duration float64) {
	if duration <= 0 || !stateBool(a.State, "canSeek") {
		return
	}
	a.command("media", map[string]any{"action": "seek", "seconds": fraction * duration})
}

func (a *App) mediaCommand(action string) {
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
