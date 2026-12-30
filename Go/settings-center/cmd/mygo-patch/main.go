// Package main prepares a private, patched copy of the pinned MyGo module.
package main

import (
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"go/format"
	"log"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
)

const modulePath = "github.com/egoist/mygo"
const moduleVersion = "v1.0.0-beta.16"

type edit struct{ from, to string }

var patches = map[string][]edit{
	// DotIsle text tuning: a Boost field on scene.TextParams. It is not an
	// upstream MyGo API; see Go/settings-center/MYGO-TEXT-MACOS.md.
	"internal/scene/scene.go": {
		{`	// Contrast enhances the contrast of mask glyphs, and SubpixelContrast
	// that of subpixel glyphs, the more the darker their color: DirectWrite's
	// grayscale enhanced contrast and enhanced contrast.
	Contrast, SubpixelContrast float32
}`, `	// Contrast enhances the contrast of mask glyphs, and SubpixelContrast
	// that of subpixel glyphs, the more the darker their color: DirectWrite's
	// grayscale enhanced contrast and enhanced contrast.
	Contrast, SubpixelContrast float32
	// Boost adds a flat amount of contrast to every mask glyph's coverage,
	// whatever its color, on top of Contrast (see TextCoverage's boost
	// parameter). DotIsle's patch extension, not upstream MyGo API: it
	// approximates macOS's stem darkening. Zero leaves the coverage as it is.
	Boost float32
}`},
	},
	// DotIsle text tuning: every site that computes a glyph's boost reads
	// TextParams.Boost instead of starting from zero. Thin glyphs keep their
	// existing ThinBoost addition on top.
	"internal/gpu/gpu.go": {
		{`				boost := float32(0)
				if g.Thin && !g.Shape {
					boost = scene.ThinBoost
				}`, `				boost := s.Text.Of(g).Boost
				if g.Thin && !g.Shape {
					boost += scene.ThinBoost
				}`},
		{`		boost := float32(0)
		if g.Thin && !g.Shape {
			boost = scene.ThinBoost
		}`, `		boost := text.Boost
		if g.Thin && !g.Shape {
			boost += scene.ThinBoost
		}`},
	},
	"internal/raster/effect.go": {
		{`		boost := float32(0)
		if g.Thin && !g.Shape {
			boost = scene.ThinBoost
		}`, `		boost := text.Boost
		if g.Thin && !g.Shape {
			boost += scene.ThinBoost
		}`},
	},
	"internal/raster/raster.go": {
		{`		contrast, boost := text.Contrast, float32(0)
		if g.Subpixel {
			contrast = text.SubpixelContrast
		}
		if g.Thin && !g.Shape {
			boost = scene.ThinBoost
		}`, `		contrast, boost := text.Contrast, text.Boost
		if g.Subpixel {
			contrast = text.SubpixelContrast
		}
		if g.Thin && !g.Shape {
			boost += scene.ThinBoost
		}`},
	},
	"internal/raster/transform.go": {
		{`				contrast, boost := text.Contrast, float32(0)
				if g.Thin && !g.Shape {
					boost = scene.ThinBoost
				}`, `				contrast, boost := text.Contrast, text.Boost
				if g.Thin && !g.Shape {
					boost += scene.ThinBoost
				}`},
	},
	"internal/gpu/d3d11/device/device.go": {
		{`"strings"
	"syscall"`, `"strings"
	"sync/atomic"
	"syscall"`},
		{`func New() (device, context uintptr, software bool, err error) {
	return create(0, hardware, warp)
}`, `func New() (device, context uintptr, software bool, err error) {
	if hardwareOnly.Load() {
		return create(0, hardware)
	}
	return create(0, hardware, warp)
}

var hardwareOnly atomic.Bool

// RequireHardware disables WARP for both window rendering and native chrome.
func RequireHardware() { hardwareOnly.Store(true) }`},
	},
	"internal/gpu/d3d11/device/shared.go": {
		{`func Acquire() (*Lease, error) {
	if d, err := AcquireOnGPU(); err == nil {
		return d, nil
	}
	return AcquireWARP()
}`, `func Acquire() (*Lease, error) {
	if d, err := AcquireOnGPU(); err == nil {
		return d, nil
	} else if hardwareOnly.Load() {
		return nil, err
	}
	return AcquireWARP()
}`},
	},
	// Query the actual click target, including overlays and out-of-bounds captures.
	// Do not change the framework's release, cancellation or hit-test semantics.
	"ui/input.go": {
		{`// pointerUp releases a press, clicking what it pressed if the pointer is`, `// DotIsleClickHeld reports a primary press awaiting a possible click.
func (c *Context) DotIsleClickHeld() bool {
	e := c.e
	if e.pressed == 0 || e.pressButton != 0 || e.pressTaken {
		return false
	}
	x := e.ext[e.pressed]
	return x != nil && x.onClick != nil
}

// pointerUp releases a press, clicking what it pressed if the pointer is`},
	},
	"ui/window.go": {
		{`import (
	"log"`, `import (
	"errors"
	"log"`},
		{`type Content struct {
	view func()
}`, `type Content struct {
	view       func()
	gpuFailure func(error)
	gpuPresent func(time.Time)
}`},
		{`h := &windowHost{conn: conn}`, `h := &windowHost{conn: conn, gpuFailure: v.gpuFailure, gpuPresent: v.gpuPresent}`},
		{`gpu   gpuRenderer`, `gpu        gpuRenderer
	gpuFailure func(error)
	gpuPresent func(time.Time)
	gpuErr     error
	gpuFailed  bool`},
		{`func (h *windowHost) event(ev platform.SurfaceEvent) bool {
	if h.detached {
		return false
	}`, `func (h *windowHost) event(ev platform.SurfaceEvent) bool {
	if h.detached || h.gpuFailed {
		return false
	}`},
		{`	defer h.ready()
	if w := wideOn.Load(); w != nil {
		w.host(h, s)
	}
	h.presents++
	h.deferred = false
	if h.render(s) {`, `	if w := wideOn.Load(); w != nil {
		w.host(h, s)
	}
	h.presents++
	h.deferred = false
	if h.render(s) {
		defer h.ready()`},
		{`	h.soft.Snap = true
	damage := h.soft.Render(s)`, `	if h.gpuFailure != nil {
		// Don't show a blank first frame or execute the software rasterizer.
		h.gpuFailed = true
		err := h.gpuErr
		if err == nil {
			err = errors.New("no hardware renderer")
		}
		if h.conn.Post != nil {
			h.conn.Post(func() { h.gpuFailure(err) })
		} else {
			h.gpuFailure(err)
		}
		return
	}
	defer h.ready()
	h.soft.Snap = true
	damage := h.soft.Render(s)`},
		{`log.Printf("mygo: drawing without the GPU: %v", err)
		g.Release()`, `h.gpuErr = err
		log.Printf("mygo: GPU frame failed: %v", err)
		g.Release()`},
		{`if os.Getenv("MYGO_GPU") == "0" || n == (platform.SurfaceNative{}) {
		return
	}
	var err error
	r := h.attachParked(n)
	if r == nil {
		r, err = newGPU(n)
	}`, `if n == (platform.SurfaceNative{}) || (h.gpuFailure == nil && os.Getenv("MYGO_GPU") == "0") {
		return
	}
	var err error
	r := h.attachParked(n)
	if r == nil {
		r, err = newGPU(n)
	}
	if h.gpuFailure != nil && err == nil && r != nil && software(r) {
		r.Release()
		r = nil
		err = errors.New("software D3D11 renderer rejected")
	}`},
		{`log.Printf("mygo: drawing without the GPU: %v", err)
		if retry {`, `h.gpuErr = err
		log.Printf("mygo: GPU renderer unavailable: %v", err)
		if retry {`},
		{`h.gpu, h.gpuSince = r, time.Now()
	h.wide = false // the renderer draws sRGB until told otherwise`, `h.gpu, h.gpuSince = r, time.Now()
	h.gpuErr = nil
	h.wide = false // the renderer draws sRGB until told otherwise
	if h.gpuPresent != nil {
		if p, ok := r.(interface{ SetPresentObserver(func(time.Time)) }); ok { p.SetPresentObserver(h.gpuPresent) }
	}`},
		{`func (h *windowHost) requestFrame() {
	if !h.detached {
		h.conn.Surface.RequestFrame()
	}
}`, `func (h *windowHost) requestFrame() {
	if h.gpuFailed {
		return
	}
	if !h.detached {
		h.conn.Surface.RequestFrame()
	}
}`},
	},
	"internal/gpu/transform.go": {
		{`const idleMaskBytes = 32 << 20`, `// DotIsle: keep two MiB of old clip masks per builder. Current masks are untouched.
const idleMaskBytes = 2 << 20`},
	},
	"internal/gpu/d3d11/d3d11.go": {
		{`"os"
	"syscall"`, `"cmp"
	"os"
	"slices"
	"syscall"`},
		{`if r.frame-r.swept >= sweepEvery {`, `if r.presentObserver != nil && uint32(hr) == 0 && !r.dev.warp { r.presentObserver(time.Now()) }
	r.trimIdleTextures()
	if r.frame-r.swept >= sweepEvery {`},
		{`type Renderer struct {`, `type Renderer struct {
	presentObserver func(time.Time)`},
		{`// presentParams returns`, `// SetPresentObserver reports successful, non-occluded hardware presents.
func (r *Renderer) SetPresentObserver(fn func(time.Time)) { r.presentObserver = fn }

// DotIsle: cap textures from previous pages even if another scheduled frame
// never comes. Do not evict anything in the current scene or touch the
// DXGI buffers, atlases, or shared video frames.
func (r *Renderer) trimIdleTextures() {
	const idleBytes = 6 << 20
	type entry struct {
		id, frame uint64
		bytes int
		canvas bool
	}
	size := func(t *texture) int { return t.w*t.h*4 }
	var bytes int
	for _, tex := range r.images {
		if tex.lastFrame != r.frame { bytes += size(tex) }
	}
	for id, tex := range r.canvases {
		if tex.lastFrame == r.frame { continue }
		c := tex.canvas.Value()
		if c == nil || c.Transient {
			freeCanvas(tex)
			delete(r.canvases, id)
		} else {
			bytes += size(&tex.texture)
		}
	}
	if bytes <= idleBytes { return }
	stale := make([]entry, 0, len(r.images)+len(r.canvases))
	for id, tex := range r.images {
		if tex.lastFrame != r.frame { stale = append(stale, entry{id, tex.lastFrame, size(tex), false}) }
	}
	for id, tex := range r.canvases {
		if tex.lastFrame != r.frame { stale = append(stale, entry{id, tex.lastFrame, size(&tex.texture), true}) }
	}
	slices.SortFunc(stale, func(a, b entry) int { return cmp.Compare(a.frame, b.frame) })
	for _, e := range stale {
		if bytes <= idleBytes { break }
		if e.canvas {
			freeCanvas(r.canvases[e.id])
			delete(r.canvases, e.id)
		} else {
			freeTexture(r.images[e.id])
			delete(r.images, e.id)
		}
		bytes -= e.bytes
	}
}

// presentParams returns`},
	},
	"internal/text/dwrite_windows.go": {
		// DotIsle: 引入 golang.org/x/sys/windows 替代旧式 syscall.UTF16PtrFromString。
		{`	"github.com/egoist/mygo/internal/scene"
	"golang.org/x/text/width"`, `	"github.com/egoist/mygo/internal/scene"
	"golang.org/x/sys/windows"
	"golang.org/x/text/width"`},
		// DotIsle text tuning: after the system's rendering parameters are
		// read, replace them with a macOS-leaning preset and turn ClearType
		// off, so glyphs get grayscale antialiasing. The helpers live in the
		// generated internal/text/dotisle_text_windows.go.
		{`	measuringModeNatural          = 0
	gridFitModeDefault            = 0`, `	measuringModeNatural          = 0
	gridFitModeDefault            = 0
	// DotIsle: no grid fitting, as macOS draws glyphs, so small text keeps
	// even stroke weights and soft edges instead of snapping to whole
	// pixels. DWRITE_GRID_FIT_MODE_NO_GRID_FIT.
	gridFitModeNone = 1`},
		{`func (e *dwrite) hinted(f *Font, id uint32, scale, dx float32, subpixel, hint bool) bitmap {
	e.settings()
	index := uint16(id)
	var advance float32
	run := dwGlyphRun{fontFace: f.native, fontEmSize: f.Size * scale, glyphCount: 1, glyphIndices: &index, glyphAdvances: &advance}
	if shifts, ok := f.data.(cellShifts); ok {
		dx += shifts[id] * scale
	}
	if f.color {
		if b, ok := e.colorGlyph(&run, dx); ok {
			return b
		}
	}
	mode, gridFit := e.mode(f, scale)
	ratio := float64(1)
	if !hint && mode != renderingModeAliased {
		gridFit = gridFitModeDisabled
		em := float64(run.fontEmSize)
		if ppem := math.Round(2 * em); ppem >= 1 && f.usesIntegerPPEM() {
			ratio = em / ppem
			run.fontEmSize = float32(ppem)
			dx /= float32(ratio)
		}
	}
	subpixel = subpixel && e.clearType
	a, r, ok := e.analyzeAs(&run, dx, 0, mode, gridFit, subpixel)
	if !ok {
		return bitmap{}
	}
	defer release(a)
	w, h := int(r.right-r.left), int(r.bottom-r.top)
	if subpixel {
		pix := e.subpixels(a, r)
		if pix == nil {
			return bitmap{}
		}
		return bitmap{left: int(r.left), top: int(r.top), w: w, h: h, pix: pix, subpixel: true}.scaleCoverage(ratio)
	}
	alpha := e.alpha(a, r)
	if alpha == nil {
		return bitmap{}
	}
	return bitmap{left: int(r.left), top: int(r.top), w: w, h: h, pix: alpha}.scaleCoverage(ratio)
}`, `func (e *dwrite) hinted(f *Font, id uint32, scale, dx float32, subpixel, hint bool) bitmap {
	e.settings()
	subpixel = subpixel && e.clearType
	index := uint16(id)
	var advance float32
	// DotIsle: rasterize plain grayscale glyphs at twice the target size and
	// average each 2x2 block back down. DirectWrite's 8-bit coverage bitmap
	// holds too few levels to draw the soft, even edges macOS gets from
	// Vello's analytic antialiasing; supersampling multiplies the levels its
	// rasterizer can express. Color and ClearType glyphs keep their paths.
	super := 1
	if hint && dotisleMacOSText() && !subpixel && !f.color {
		super = dotisleTextSupersample()
	}
	run := dwGlyphRun{fontFace: f.native, fontEmSize: f.Size * scale * float32(super), glyphCount: 1, glyphIndices: &index, glyphAdvances: &advance}
	if shifts, ok := f.data.(cellShifts); ok {
		dx += shifts[id] * scale
	}
	if f.color {
		if b, ok := e.colorGlyph(&run, dx); ok {
			return b
		}
	}
	dx *= float32(super)
	mode, gridFit := e.mode(f, scale*float32(super))
	ratio := float64(1)
	if !hint && mode != renderingModeAliased {
		gridFit = gridFitModeDisabled
		em := float64(run.fontEmSize)
		if ppem := math.Round(2 * em); ppem >= 1 && f.usesIntegerPPEM() {
			ratio = em / ppem
			run.fontEmSize = float32(ppem)
			dx /= float32(ratio)
		}
	} else if dotisleMacOSText() && dotisleTextGridFit() == "none" {
		gridFit = gridFitModeNone
	}
	a, r, ok := e.analyzeAs(&run, dx, 0, mode, gridFit, subpixel)
	if !ok {
		return bitmap{}
	}
	defer release(a)
	w, h := int(r.right-r.left), int(r.bottom-r.top)
	if subpixel {
		pix := e.subpixels(a, r)
		if pix == nil {
			return bitmap{}
		}
		return bitmap{left: int(r.left), top: int(r.top), w: w, h: h, pix: pix, subpixel: true}.scaleCoverage(ratio)
	}
	alpha := e.alpha(a, r)
	if alpha == nil {
		return bitmap{}
	}
	if super > 1 {
		var left, top int
		alpha, w, h, left, top = dotisleDownsample2(alpha, w, h, int(r.left), int(r.top))
		return bitmap{left: left, top: top, w: w, h: h, pix: alpha}
	}
	return bitmap{left: int(r.left), top: int(r.top), w: w, h: h, pix: alpha}.scaleCoverage(ratio)
}`},
		{`	e.clearType = !e.aliased && kind == feFontSmoothingClearType && geometry != pixelGeometryFlat
}`, `	e.clearType = !e.aliased && kind == feFontSmoothingClearType && geometry != pixelGeometryFlat
	if dotisleMacOSText() {
		e.text = scene.TextParams{
			GammaRatios: scene.GammaRatios(dotisleTextGamma()),
			Contrast:    dotisleTextContrast(gray),
			Boost:       dotisleTextBoost(),
		}
		e.clearType = false
	}
}`},
		{`		f.face = e.matchFace(e.collection(custom), family, weight, italic)
		if inst := weightInstance(f.face, weight); inst != 0 {
			release(f.face)
			f = dwFace{inst, true}
		}`, `		f.face = e.matchFace(e.collection(custom), family, weight, italic)
		// DotIsle: match a weight against the family's named instances as
		// DirectWrite does, as MyGo v0.9 did, instead of instancing a
		// variable font's weight axis (#2137). The control center's text
		// weight output must stay what it was; weightAxes then sees no
		// axis face and leaves each layout's runs alone.`},
		{`	set, err := e.fileSet(file)
	if err != nil {
		release(file)
		return err
	}
	var names []string`, `	return e.registerFile(file, family)
}

// RegisterFontFile adds a local font file to the system's text, as
// RegisterFont does font data: every System New makes takes it again, each
// with a file reference of its own, so a Tester's window draws it too. The
// file stays where it is, and must not move or change afterwards.
func (s *System) RegisterFontFile(path, family string) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	e, ok := s.engine().(*dwrite)
	if !ok || e.factory5 == 0 {
		return errors.New("mygo: adding fonts needs Windows 10 version 1703 or later")
	}
	if err := e.registerFileAt(path, family); err != nil {
		return err
	}
	appFonts.mu.Lock()
	if !hasAppFontFile(path, family) {
		appFonts.fonts = append(appFonts.fonts, appFontData{path: path, family: family})
	}
	appFonts.mu.Unlock()
	registeringFonts.Do(func() { appFontsRegistered, layoutFontStale = forgetAppFonts, (*System).staleFont })
	s.forgetRegistered(nil)
	return nil
}

// hasAppFontFile reports whether the app registered the font file at path
// under family already. appFonts.mu is held.
func hasAppFontFile(path, family string) bool {
	return slices.ContainsFunc(appFonts.fonts, func(f appFontData) bool {
		return f.path == path && f.family == family
	})
}

// registerFileAt adds the font file at path under family, or under its own
// family names when family is "".
func (e *dwrite) registerFileAt(path, family string) error {
	if e.factory5 == 0 {
		return errors.New("mygo: adding fonts needs Windows 10 version 1703 or later")
	}
	name, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return err
	}
	const factoryCreateFontFileReference = 7 // IDWriteFactory::CreateFontFileReference
	var file uintptr
	hr := call(e.factory, factoryCreateFontFileReference, uintptr(unsafe.Pointer(name)), 0, uintptr(unsafe.Pointer(&file)))
	runtime.KeepAlive(name)
	if failed(hr) {
		return fmt.Errorf("mygo: cannot open font file (HRESULT %#08x)", uint32(hr))
	}
	return e.registerFile(file, family)
}

// registerFile takes ownership of the font file reference.
func (e *dwrite) registerFile(file uintptr, family string) error {
	set, err := e.fileSet(file)
	if err != nil {
		release(file)
		return err
	}
	var names []string`},
	},
	"internal/text/layout.go": {
		{`type appFontData struct {
	data   []byte
	family string
}`, `type appFontData struct {
	data []byte
	// path is the file of a font the app registered by path
	// (System.RegisterFontFile), whose data is empty.
	path   string
	family string
}`},
		{`appFonts.fonts = append(appFonts.fonts, appFontData{data, family})`, `appFonts.fonts = append(appFonts.fonts, appFontData{data: data, family: family})`},
		{`	for _, f := range fonts {
		// Shared's engine read it already.
		_ = s.engine().register(f.data, f.family)
	}`, `	for _, f := range fonts {
		// Shared's engine read it already.
		if f.path != "" {
			if r, ok := s.engine().(interface{ registerFileAt(string, string) error }); ok {
				_ = r.registerFileAt(f.path, f.family)
			}
			continue
		}
		_ = s.engine().register(f.data, f.family)
	}`},
	},
}

const textPresetAPI = `//go:build windows && (amd64 || arm64)

package text

import (
	"os"
	"strconv"
	"strings"
)

// DotIsle's patch extension, not upstream MyGo API: a macOS-leaning text
// preset that dwrite.settings applies after reading the system's rendering
// parameters. See Go/settings-center/MYGO-TEXT-MACOS.md.

// dotisleMacOSText reports whether the macOS-leaning preset is on. It is on
// by default; DOTISLE_TEXT_MACOS=0, false or off turns it off and leaves the
// system's own parameters untouched.
func dotisleMacOSText() bool {
	switch strings.ToLower(strings.TrimSpace(os.Getenv("DOTISLE_TEXT_MACOS"))) {
	case "0", "false", "off":
		return false
	}
	return true
}

// dotisleTextGamma is DOTISLE_TEXT_GAMMA, default 1.8 (CoreText classic blend gamma), clamped to 1.0-2.2.
func dotisleTextGamma() float32 {
	g := float32(1.8)
	if v, ok := dotisleEnvFloat("DOTISLE_TEXT_GAMMA"); ok {
		g = v
	}
	return min(max(g, 1), 2.2)
}

// dotisleTextContrast is DOTISLE_TEXT_CONTRAST, defaulting to 0.58 for smooth macOS-grade edge density, clamped to 0-1.
func dotisleTextContrast(gray float32) float32 {
	_ = gray
	c := float32(0.58)
	if v, ok := dotisleEnvFloat("DOTISLE_TEXT_CONTRAST"); ok {
		c = v
	}
	return min(max(c, 0), 1)
}

// dotisleTextBoost is DOTISLE_TEXT_BOOST, default 0.36 (optical stem darkening), clamped to 0-0.5.
func dotisleTextBoost() float32 {
	b := float32(0.36)
	if v, ok := dotisleEnvFloat("DOTISLE_TEXT_BOOST"); ok {
		b = v
	}
	return min(max(b, 0), 0.5)
}

// dotisleTextGridFit is DOTISLE_TEXT_GRIDFIT, "none" (the default) to draw
// glyphs without grid fitting, as macOS does, or "default" to use the grid
// fitting DirectWrite recommends, as MyGo did before this patch.
func dotisleTextGridFit() string {
	switch strings.ToLower(strings.TrimSpace(os.Getenv("DOTISLE_TEXT_GRIDFIT"))) {
	case "default", "system", "recommended":
		return "default"
	}
	return "none"
}

// dotisleTextSupersample reports how many times larger than the target size
// glyphs are rasterized before being averaged down: 2 unless
// DOTISLE_TEXT_SUPERSAMPLE is 0, 1, false or off. See dwrite.glyph.
func dotisleTextSupersample() int {
	switch strings.ToLower(strings.TrimSpace(os.Getenv("DOTISLE_TEXT_SUPERSAMPLE"))) {
	case "0", "1", "false", "off":
		return 1
	}
	return 2
}

// dotisleDownsample2 downsamples a 2x supersampled coverage bitmap into 1x
// using a soft 4x4 tent kernel ([1,3,3,1] x [1,3,3,1] / 64) for smooth,
// halo-free macOS-grade glyph antialiasing while preserving subpixel phase.
func dotisleDownsample2(pix []byte, w, h, left, top int) ([]byte, int, int, int, int) {
	l, t := dotisleFloorDiv2(left), dotisleFloorDiv2(top)
	outW := dotisleCeilDiv2(left+w) - l
	outH := dotisleCeilDiv2(top+h) - t
	if outW <= 0 || outH <= 0 {
		return nil, 0, 0, 0, 0
	}
	out := make([]byte, outW*outH)
	weights := [4]int{1, 3, 3, 1}
	for j := 0; j < outH; j++ {
		baseY := (t+j)*2 - top - 1
		for i := 0; i < outW; i++ {
			baseX := (l+i)*2 - left - 1
			sum := 0
			for dy := 0; dy < 4; dy++ {
				sy := baseY + dy
				if sy < 0 || sy >= h {
					continue
				}
				wy := weights[dy]
				row := sy * w
				for dx := 0; dx < 4; dx++ {
					sx := baseX + dx
					if sx < 0 || sx >= w {
						continue
					}
					sum += int(pix[row+sx]) * wy * weights[dx]
				}
			}
			out[j*outW+i] = byte((sum + 32) >> 6)
		}
	}
	return out, outW, outH, l, t
}

// dotisleFloorDiv2 divides by two rounding down, and dotisleCeilDiv2 rounds
// up, unlike Go's truncation towards zero.
func dotisleFloorDiv2(a int) int {
	if a < 0 && a%2 != 0 {
		return a/2 - 1
	}
	return a / 2
}

func dotisleCeilDiv2(a int) int {
	return -dotisleFloorDiv2(-a)
}

// dotisleEnvFloat parses an environment variable as a float, and reports
// whether it held one.
func dotisleEnvFloat(name string) (float32, bool) {
	v, err := strconv.ParseFloat(strings.TrimSpace(os.Getenv(name)), 32)
	if err != nil {
		return 0, false
	}
	return float32(v), true
}
`

const fontAPI = `//go:build windows && (amd64 || arm64)

package ui

import "github.com/egoist/mygo/internal/text"

// RegisterFontFile registers a font by absolute file path. Keep the file in
// place for the lifetime of the process.
func RegisterFontFile(path, family string) error {
	return text.Shared().RegisterFontFile(path, family)
}
`

const hardwareAPI = `//go:build windows && (amd64 || arm64)

package ui

import (
    "time"
    "github.com/egoist/mygo/internal/gpu/d3d11/device"
)

// RequireHardwareRendering rejects both software D3D and memory rasterization
// for this content. Call before creating the window; WARP is disabled in the
// process so native chrome cannot independently fall back to it.
func (c *Content) RequireHardwareRendering(onFailure func(error), onPresent func(time.Time)) {
    if onFailure == nil { panic("mygo: missing hardware failure handler") }
    device.RequireHardware()
    c.gpuFailure = onFailure
    c.gpuPresent = onPresent
}
`

const hardwareTests = `package ui

import (
    "errors"
    "testing"
)

func TestDotIsleHardwareOnly(t *testing.T) {
    t.Run("hardware ignores software override", func(t *testing.T) {
        r := &testGPU{}
        h, s, frame := windowGPUHost(t, nil, func() (gpuRenderer, error) { return r, nil })
        t.Setenv("MYGO_GPU", "0")
        h.gpuFailure = func(err error) { t.Fatal(err) }
        frame()
        if r.frames != 1 || s.pixels != 0 || !h.shown { t.Fatal("hardware did not present") }
    })
    t.Run("no device", func(t *testing.T) {
        calls := 0
        h, s, frame := windowGPUHost(t, nil, func() (gpuRenderer, error) { return nil, errors.New("no device") })
        h.gpuFailure = func(error) { calls++ }
        frame()
        frame()
        if s.pixels != 0 || h.shown || calls != 1 { t.Fatal("failed window presented or retried") }
    })
    t.Run("removed device cannot fall back to WARP", func(t *testing.T) {
        hw, sw := &testGPU{}, &softGPU{}
        lost := false
        h, s, frame := windowGPUHost(t, nil, func() (gpuRenderer, error) {
            if lost { return sw, nil }
            return hw, nil
        })
        calls := 0
        h.gpuFailure = func(error) { calls++ }
        frame()
        hw.fail, lost = true, true
        frame()
        frame()
        if hw.frames != 1 || hw.released != 1 || sw.frames != 0 || sw.released != 1 || s.pixels != 0 || calls != 1 {
            t.Fatal("device loss fell back or did not stop the window")
        }
    })
}
`

func main() {
	goExe := flag.String("go", "go", "Go toolchain used for the build")
	out := flag.String("out", "", "path for the generated .mod file")
	flag.Parse()
	if err := prepare(*goExe, *out); err != nil {
		log.Fatal(err)
	}
}

func prepare(goExe, out string) error {
	if filepath.Ext(out) != ".mod" || filepath.Base(out) == "go.mod" {
		return errors.New("-out must name an alternate .mod file")
	}
	cmd := exec.Command(goExe, "mod", "download", "-json", modulePath)
	cmd.Stderr = os.Stderr
	raw, err := cmd.Output()
	if err != nil {
		return err
	}
	var mod struct{ Dir, Version string }
	if err := json.Unmarshal(raw, &mod); err != nil {
		return err
	}
	if mod.Version != moduleVersion || mod.Dir == "" {
		return fmt.Errorf("MyGo patch requires %s %s, got %s", modulePath, moduleVersion, mod.Version)
	}
	out, err = filepath.Abs(out)
	if err != nil {
		return err
	}
	if err := os.MkdirAll(filepath.Dir(out), 0755); err != nil {
		return err
	}
	generated, err := os.MkdirTemp(filepath.Dir(out), "mygo-"+moduleVersion+"-")
	if err != nil {
		return err
	}
	if err := os.CopyFS(generated, os.DirFS(mod.Dir)); err != nil {
		return err
	}
	write := func(rel, source string) error {
		file := filepath.Join(generated, rel)
		if err := os.MkdirAll(filepath.Dir(file), 0755); err != nil {
			return err
		}
		buf, err := format.Source([]byte(source))
		if err != nil {
			return fmt.Errorf("format %s: %w", rel, err)
		}
		return os.WriteFile(file, buf, 0644)
	}
	for rel, edits := range patches {
		buf, err := os.ReadFile(filepath.Join(mod.Dir, rel))
		if err != nil {
			return err
		}
		source := strings.ReplaceAll(string(buf), "\r\n", "\n")
		for _, patch := range edits {
			if strings.Count(source, patch.from) != 1 {
				return fmt.Errorf("MyGo patch anchor not unique in %s: %q", rel, patch.from)
			}
			source = strings.Replace(source, patch.from, patch.to, 1)
		}
		if err := write(rel, source); err != nil {
			return err
		}
	}
	if err := write("internal/text/dotisle_text_windows.go", textPresetAPI); err != nil {
		return err
	}
	if err := write("ui/dotisle_font_file_windows.go", fontAPI); err != nil {
		return err
	}
	if err := write("ui/dotisle_hardware_windows.go", hardwareAPI); err != nil {
		return err
	}
	if err := write("ui/dotisle_hardware_test.go", hardwareTests); err != nil {
		return err
	}
	for _, suffix := range []string{".mod", ".sum"} {
		buf, err := os.ReadFile("go" + suffix)
		if err != nil {
			return err
		}
		if err := os.WriteFile(strings.TrimSuffix(out, ".mod")+suffix, buf, 0644); err != nil {
			return err
		}
	}
	editMod := exec.Command(goExe, "mod", "edit", "-modfile="+out, "-replace="+modulePath+"="+filepath.ToSlash(generated))
	editMod.Stdout, editMod.Stderr = os.Stdout, os.Stderr
	return editMod.Run()
}
