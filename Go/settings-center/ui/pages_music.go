// The music page (views.rs fn music) and its transport, at Original-theme geometry.
package ui

import (
	"bytes"
	"dotisle/settings/i18n"
	"dotisle/settings/island"
	"errors"
	"image"
	"io"
	"os"
	"sync"
	"time"

	"github.com/egoist/mygo"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// coverCacheMax is the longest side a cover is kept at. The largest place the
// control center shows it is a 300 DIP card, 600 pixels on a 200% display, so
// 1024 stays sharp there while a 3000×3000 cover no longer costs ~48 MB of
// pixels and halved levels.
const (
	coverCacheMax            = 1024
	coverNegativeRetryWindow = time.Second
	coverMaxFileBytes        = 32 << 20 // 32 MiB upper bound when reading compressed cover bytes
	coverMaxDecodeDim        = 8192     // max width or height allowed before full image decode
	coverMaxDecodePixels     = 32 << 20 // 33,554,432 pixels (~128 MiB 8-bit RGBA / ~256 MiB 16-bit RGBA)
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

// clearCoverCache drops the decoded cover and its frost, for when no cover
// should show: the island reports no track, or the cover path is empty.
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
		return coverDecodeResult{
			failure: coverFailureCorrupt,
			size:    size,
			modTime: modTime,
		}
	}
	if size > coverMaxFileBytes {
		return coverDecodeResult{
			failure: coverFailureCorrupt,
			size:    size,
			modTime: modTime,
		}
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
		return coverDecodeResult{
			failure: coverFailureCorrupt,
			size:    size,
			modTime: modTime,
		}
	}
	cfg, _, err := image.DecodeConfig(bytes.NewReader(data))
	if err != nil || !coverDimensionsAllowed(cfg.Width, cfg.Height) {
		return coverDecodeResult{
			failure: coverFailureCorrupt,
			size:    size,
			modTime: modTime,
		}
	}
	src, _, err := coverDecodeImage(bytes.NewReader(data))
	if err != nil {
		return coverDecodeResult{
			failure: coverFailureCorrupt,
			size:    size,
			modTime: modTime,
		}
	}
	if !coverDimensionsAllowed(src.Bounds().Dx(), src.Bounds().Dy()) {
		return coverDecodeResult{
			failure: coverFailureCorrupt,
			size:    size,
			modTime: modTime,
		}
	}
	w, h := fitWithin(src.Bounds().Dx(), src.Bounds().Dy(), coverCacheMax, coverCacheMax)
	if w <= 0 || h <= 0 {
		return coverDecodeResult{
			failure: coverFailureCorrupt,
			size:    size,
			modTime: modTime,
		}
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

// coverBitmap returns the cached cover preview immediately, or schedules a
// background decode on cache miss without blocking the UI thread.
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

func (a *App) str(stateKey ...string) string {
	cur := a.State
	for _, key := range stateKey {
		if cur == nil {
			return ""
		}
		next, ok := cur[key].(map[string]any)
		if !ok {
			v, _ := cur[key].(string)
			return v
		}
		cur = next
	}
	return ""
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

// musicPage mirrors views.rs fn music at Original geometry.
func (a *App) musicPage(x, y, w float32) {
	p := &a.Palette
	s := &p.Scheme
	hasTrack := a.hasTrack()

	Panel(p, x, y, w, 300, s.PrimaryContainer)
	a.recordDisc(x+24, y+24, 252, 252)
	px := x + 310
	avail := w - 340
	status := tr(i18n.KeyUiOverview601c73a785)
	if a.ConnErr != "" {
		status = tr(i18n.KeyUiOverview601c73a785)
	} else if hasTrack {
		status = tr(i18n.KeyUiOverview6099854c7c)
	}
	Label(status, px, y+25, 12, s.OnPrimaryContainer, true, avail)
	Label(a.trackTitle(), px, y+60, 36, s.OnPrimaryContainer, true, avail)
	Label(a.trackArtist(), px, y+113, 16, s.OnPrimaryContainer, false, avail)

	// Progress with the interpolated position; the knob previews the drag and
	// commits the absolute-second seek on release.
	fraction, duration := a.mediaFraction()
	Seekbar(p, tr(i18n.KeyUiDashboard7a5c0fd3), px, y+164, avail, 28, fraction,
		hasTrack && stateBool(a.State, "canSeek"), func(f float64) {
			a.seekTo(f, duration)
		})
	a.playerControls(px+avail/2-88, y+218, true)

	body := float32(320)
	if hasTrack && !stateBool(a.State, "canSeek") {
		statusText := stateString(a.State, tr(i18n.KeyUiPagesMusicD46df252), "seekStatus")
		Panel(p, x, y+body, w, 64, s.Container)
		Label(tr(i18n.KeyUiDashboard7a5c0fd3), x+24, y+body+12, 15, s.OnSurface, true, 200)
		Label(statusText, x+24, y+body+38, 12, s.OnSurfaceVariant, false, w-280)
		if src := stateString(a.State, "", "player"); equalFold(src, "cloudmusic.exe") &&
			statusText == tr(i18n.KeyUiPagesMusicD46df252) {
			Button(p, tr(i18n.KeyUiPagesMusic602cb4e9), x+w-216, y+body+10, 192, 44,
				tr(i18n.KeyUiPagesMusic602cb4e9), "", true, true, func() {
					a.command("neteaseEnableSilent", nil)
				})
		}
		body += 88
	}

	// Lyric card with the word-scan highlight clip and translation.
	Panel(p, x, y+body, w, 194, s.Container)
	Label(tr(i18n.KeyUiPagesMusic315d810f), x+26, y+body+22, 13, s.OnSurfaceVariant, true, 100)
	line := stateString(a.lyricFrame(), tr(i18n.KeyUiPagesHomeCards0c446fd6), "currentLine")
	Label(line, x+26, y+body+56, 28, s.OnSurface, true, w-52)
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if a.Prefs.WordHighlight && hasTrack {
		scan, _ := stateFloat(a.lyricFrame(), "wordFraction")
		if scan > 1 {
			scan = 1
		}
		if scan > 0 {
			// TODO(mygo 1.0): .Width(float32(float64(w-52) * scan)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(x+26), style.Top(y+body+54), style.Width(float32(float64(w-52)*scan)), style.Height(45), style.Overflow(style.Clip)).Children(func() {
				// TODO(mygo 1.0): .TextColor(Col(s.Primary)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Text(line).Style(style.FontSize(28), style.FixedLineHeight(LineHeight(28)), style.TextColor(Col(s.Primary)), style.FontWeight(500), style.SingleLine(true))
			})
		}
	}
	if a.Prefs.Translation {
		Label(stateString(a.lyricFrame(), "", "currentTranslation"),
			x+28, y+body+105, 14, s.OnSurfaceVariant, false, w-56)
	}
	Label(stateString(a.lyricFrame(), tr(i18n.KeyUiPagesMusic4b6ec05c), "nextLine"),
		x+28, y+body+147, 18, s.OnSurfaceVariant, false, w-56)

	// Offset card: ±100 ms lyric sync (Action::Offset).
	oy := y + body + 214
	Panel(p, x, oy, w, 72, s.High)
	Label(tr(i18n.KeyUiPagesIsland4319e8cb), x+24, oy+13, 15, s.OnSurface, true, 200)
	Label(tr(i18n.KeyUiPagesMusic69d353f5), x+24, oy+39, 12, s.OnSurfaceVariant, false, w-300)
	IconButton(p, tr(i18n.KeyUiPagesMusic1338ea21), x+w-238, oy+14, 44, 44, "arrow_back", false, true, func() {
		a.shiftOffset(-100)
	})
	CenteredText(formatOffset(a.Prefs.OffsetMs), x+w-187, oy+14, 120, 44, 15, s.Primary, true)
	IconButton(p, tr(i18n.KeyUiPagesMusicC116f4d4), x+w-60, oy+14, 44, 44, "arrow_forward", false, true, func() {
		a.shiftOffset(100)
	})
}

func (a *App) shiftOffset(delta int) {
	before := a.Prefs
	a.Prefs.OffsetMs += delta
	if a.Prefs.OffsetMs < -10000 {
		a.Prefs.OffsetMs = -10000
	}
	if a.Prefs.OffsetMs > 10000 {
		a.Prefs.OffsetMs = 10000
	}
	if !a.savePrefs() {
		a.Prefs = before
		return
	}
	a.pushNative("OffsetMilliseconds", a.Prefs.OffsetMs)
}

func formatOffset(v int) string {
	sign := "+"
	if v < 0 {
		sign = "-"
	}
	return sign + itoa(abs(v)) + " ms"
}

func abs(v int) int {
	if v < 0 {
		return -v
	}
	return v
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

// recordDisc is views.rs record: the 15px-radius cover, or the tonal placeholder.
func (a *App) recordDisc(x, y, w, h float32) {
	p := &a.Palette
	s := &p.Scheme
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if bmp := a.coverBitmap(); bmp != nil {
		ui.Image(bmp).
			Fit(ui.Cover).Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(15))
		return
	}
	// TODO(mygo 1.0): .Background(Col(s.SecondaryContainer)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(15), style.Background(Col(s.SecondaryContainer))).Children(func() {
		size := float32(float64(minF(w, h)) * 0.32)
		// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
		if svg := Symbol("music_note"); svg != nil {
			// TODO(mygo 1.0): .FontSize(size) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.FontSize(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .TextColor(Col(s.OnSurfaceVariant)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Left((w - size) / 2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top((h - size) / 2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Icon(svg).Style(style.FontSize(size), style.TextColor(Col(s.OnSurfaceVariant)), style.Position(style.Absolute), style.Left((w-size)/2), style.Top((h-size)/2))
		}
	})
}

func minF(a, b float32) float32 {
	if a < b {
		return a
	}
	return b
}

// playerControls is views.rs player_controls: Reef transport at 64px play.
func (a *App) playerControls(x, y float32, large bool) {
	p := &a.Palette
	s := &p.Scheme
	playing := stateBool(a.State, "isPlaying")
	hasTrack := a.hasTrack()
	size := float32(52)
	if large {
		size = 64
	}
	pad := (size - 44) / 2
	enabled := hasTrack

	// Prev (Reef: bare icon).
	// TODO(mygo 1.0): .Top(y + pad) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	prev := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x), style.Top(y+pad), style.Width(44), style.Height(44), style.Justify(style.Center), style.Align(style.Center), style.Radius(22)).Label(tr(i18n.KeyWidgetMenuPrevTrack))
	if !enabled {
		prev.Disabled(true)
	}
	hoverLayer(&prev, style.Transparent, s.OnSurface, enabled)
	prev.OnClick(func() {
		if enabled {
			a.mediaCommand("previous")
		}
	})
	prev.Children(func() {
		// TODO(mygo 1.0): .TextColor(Col(s.OnSurface)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Icon(Symbol("skip_previous")).Style(style.FontSize(22), style.TextColor(Col(s.OnSurface)))
	})

	// Play/pause (Reef: accent fill, radius morphs square while playing).
	var playGlyph string
	if playing {
		playGlyph = "pause"
	} else {
		playGlyph = "play_arrow"
	}
	radius := size * 0.5
	if playing {
		radius = size * 0.28
	}
	// TODO(mygo 1.0): .Background(Col(s.Primary)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	play := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x+56), style.Top(y), style.Width(size), style.Height(size), style.Justify(style.Center), style.Align(style.Center), style.Radius(radius), style.Background(Col(s.Primary))).Label(map[bool]string{true: tr(i18n.KeyUiDashboard00673eae), false: tr(i18n.KeyUiDashboardEc6b94fc)}[playing])
	if !enabled {
		play.Disabled(true)
	}
	hoverLayer(&play, Col(s.Primary), s.OnPrimary, enabled)
	play.OnClick(func() {
		if enabled {
			a.mediaCommand("toggle")
		}
	})
	play.Children(func() {
		// TODO(mygo 1.0): .TextColor(Col(s.OnPrimary)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Icon(Symbol(playGlyph)).Style(style.FontSize(24), style.TextColor(Col(s.OnPrimary)))
	})

	// Next (Reef: bare icon).
	// TODO(mygo 1.0): .Top(y + pad) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	next := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x+size+68), style.Top(y+pad), style.Width(44), style.Height(44), style.Justify(style.Center), style.Align(style.Center), style.Radius(22)).Label(tr(i18n.KeyWidgetMenuNextTrack))
	if !enabled {
		next.Disabled(true)
	}
	hoverLayer(&next, style.Transparent, s.OnSurface, enabled)
	next.OnClick(func() {
		if enabled {
			a.mediaCommand("next")
		}
	})
	next.Children(func() {
		// TODO(mygo 1.0): .TextColor(Col(s.OnSurface)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Icon(Symbol("skip_next")).Style(style.FontSize(22), style.TextColor(Col(s.OnSurface)))
	})
}

// keep the island import used (cover path reads run through the worker state).
var _ = island.Request
