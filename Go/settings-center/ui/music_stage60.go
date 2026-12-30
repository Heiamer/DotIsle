package ui

import (
	"image"
	"image/color"
	"image/png"
	"math"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"

	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// All animation is opt-in and bounded. Offline audition values never enter the
// real settings, even when a connection arrives halfway through the preview.
type musicStage60 struct {
	start           time.Time
	playing         bool
	userPaused      bool
	elapsed         time.Duration
	plain           bool
	expandedDemo    bool
	useExample      bool
	native          motionFrames60
	demo            [3]*bool
	preview         string
	materialPreview string
	layers          lyricLayers60
	wordPreview     string

	// 在线点击特效芯片时的短乐观显示状态，避免异步 IPC 往返延迟导致预演画面滞后或错过转场窗口
	liveLine       string
	liveLineBase   string
	liveLineAt     time.Time
	liveWord       string
	liveWordBase   string
	liveWordAt     time.Time
	liveMat        string
	liveMatBase    string
	liveMatAt      time.Time
	liveLayers     lyricLayers60
	liveLayersBase lyricLayers60
	liveLayersAt   [4]time.Time
}

var lineModes60 = [...]string{"Slide", "Scatter", "Ink", "Flip", "Curtain", "Wave", "Zoom", "Comet"}
var lineModeNames60 = [...]string{"轻移", "星散", "潮墨", "翻页", "启幕", "风弦", "推镜", "流萤"}

func lineModeTitle60(key string) string {
	for i, name := range lineModes60 {
		if name == key {
			return lineModeNames60[i]
		}
	}
	return "轻移"
}

func materialTitle60(key string) string {
	for _, opt := range materialOptions {
		if opt[1] == key {
			return opt[0]
		}
	}
	return "曜黑哑光"
}

func (a *App) linePicker60(t *tokens60, x, y, w float32) string {
	m, live := &a.musicStage, a.Connected
	native := a.islandString("LyricTransition", "Slide")
	mode := native
	if !live {
		if m.preview != "" {
			mode = m.preview
		}
	} else if a.onCommand == nil && m.liveLine != "" {
		if native != m.liveLineBase || ui.Current().Now().Sub(m.liveLineAt) > 800*time.Millisecond {
			m.liveLine = ""
		} else {
			mode = m.liveLine
		}
	}
	selected := 0
	for i, name := range lineModes60 {
		if name == mode {
			selected = i
		}
	}
	choose := func(i int) {
		if live != a.Connected {
			return
		}
		if live {
			m.liveLine = lineModes60[i]
			m.liveLineBase = native
			m.liveLineAt = ui.Current().Now()
			a.pushNative("LyricTransition", lineModes60[i])
		} else {
			m.preview = lineModes60[i]
		}
		if a.Page == PageHome || a.Page == PageIsland60 {
			m.plain, m.userPaused, m.playing = false, false, true
			m.start, m.elapsed = time.Time{}, stageDuration60/2-180*time.Millisecond
		}
		a.requestRebuild()
	}
	cols, cell := chipGrid60(w, len(lineModeNames60))
	for i, name := range lineModeNames60 {
		i := i
		kind := ButtonKindInset
		if i == selected {
			kind = ButtonKindChipOn
		}
		Button60(t, "lyric-mode-"+lineModes60[i], x+float32(i%cols)*(cell+chipGap60), y+float32(i/cols)*chipPitch60, cell, chipH60, name, "", kind, true, func() { choose(i) }).AccessSelected(i == selected)
	}
	return lineModes60[selected]
}

var musicOptions60 = [...]struct {
	key, name, detail string
	initial           bool
}{
	{"WordHighlight", "逐字高亮", "跟随歌词时间轴逐字点亮", true},
	{"LyricColorFromCover", "封面取色", "用封面色点亮已唱部分（默认纯白）", false},
	{"MusicGlowEnabled", "音乐光晕", "在经典岛外沿铺一层柔光", false},
}

const stageDuration60 = 8 * time.Second

const chipGap60, chipH60, chipPitch60 float32 = 6, 30, 36

// chipGrid60 fits equal chips into w: eight a row, or four when that is tight.
func chipGrid60(w float32, count int) (cols int, cell float32) {
	cols = 8
	if w < 520 {
		cols = 4
	}
	cols = max(1, min(cols, count, int((w+chipGap60)/(54+chipGap60))))
	return cols, (w - float32(cols-1)*chipGap60) / float32(cols)
}

func chipGridH60(w float32, count int) float32 {
	cols, _ := chipGrid60(w, count)
	return float32((count+cols-1)/cols)*chipPitch60 - chipGap60
}

func (a *App) musicStageView60(t *tokens60, x, y, w float32) float32 {
	m := &a.musicStage
	now := ui.Current().Now()
	sceneH := min(float32(320), max(float32(244), ui.Current().Size().Get().Height-516))
	visible := a.Win == nil || (a.centerVisible && !a.Win.IsMinimized())
	media, _ := a.State["media"].(map[string]any)
	canFollow := a.Connected && a.Win != nil && stateString(media, "", "title") != ""
	follow := canFollow && !m.useExample
	if follow {
		m.playing = false
		m.start = time.Time{}
	}
	// 进入动效预演页默认自动循环演示（除非用户手动点击暂停或开启系统减少动效）
	if visible && !follow && !m.userPaused && !m.playing && !t.reducedMotion && !ui.Current().Preferences().ReduceMotion {
		m.playing = true
		m.start = now.Add(-m.elapsed)
	}
	if m.playing {
		if !visible {
			m.playing = false
			m.start = time.Time{}
		} else {
			if m.start.IsZero() {
				m.start = now.Add(-m.elapsed)
			}
			m.elapsed = max(time.Duration(0), now.Sub(m.start))
			// 满 8 秒自动无缝循环播放
			if m.elapsed >= stageDuration60 {
				m.elapsed = m.elapsed % stageDuration60
				m.start = now.Add(-m.elapsed)
			}
			if !a.Connected || a.Win == nil {
				m.native.schedule(a, now.Add(time.Second/15))
			}
		}
	}
	phase := float64(m.elapsed) / float64(stageDuration60)
	if !m.playing && m.elapsed == 0 {
		phase = .28
	}
	const barH float32 = 34
	stageH := 12 + sceneH + 12 + barH + 12
	card60(t, x, y, w, stageH, 0)

	// The controls below own the values; draw them first, then the scene.
	var effects [3]bool
	for i, opt := range musicOptions60 {
		effects[i] = a.leafBool(opt.key, opt.initial)
		if !a.Connected && m.demo[i] != nil {
			effects[i] = *m.demo[i]
		}
	}
	mode, word, layers, end := a.stageControls60(t, x, y+stageH+themes.CardGap60, w, effects)
	if m.plain {
		effects = [3]bool{}
		mode, word = "", "None"
		layers = lyricLayers60{}
	}
	if visible {
		a.musicScene60(t, x+12, y+12, w-24, sceneH, phase, effects, mode, word, layers, follow)
	} else if m.native.active || m.native.cancel != nil {
		m.native.reset()
	}

	action, icon := "播放示例", "play_arrow"
	if m.playing {
		action, icon = "暂停示例", "pause"
	} else if m.elapsed > 0 {
		action = "继续示例"
	}
	barY := y + 12 + sceneH + 12
	if follow {
		action, icon = "切换示例", ""
	}
	Button60(t, "stage-play", x+12, barY, 104, barH, action, icon, ButtonKindSecondary, true, func() {
		if follow {
			m.useExample = true
		}
		m.playing = !m.playing
		m.userPaused = !m.playing
		m.start = time.Time{}
		a.requestRebuild()
	})
	segmented60(t, []string{"胶囊态", "展开卡"}, x+124, barY, 132, barH, boolInt(m.expandedDemo), func(i int) {
		m.expandedDemo = i == 1
		a.requestRebuild()
	})
	space := w - 432
	if canFollow && !follow && space >= 68 {
		Button60(t, "stage-follow", x+264, barY, min(space, 96), barH, "跟随播放", "", ButtonKindText, true, func() {
			m.useExample = false
			a.requestRebuild()
		})
	} else if space >= 80 {
		elapsed, duration := phase*stageDuration60.Seconds(), stageDuration60.Seconds()
		if follow {
			elapsed, _ = media["position"].(float64)
			duration, _ = media["duration"].(float64)
		}
		if duration > 0 {
			times := clock60(elapsed) + " / " + clock60(duration)
			width := textWidth60(times, 12) + 8
			if space > width+32 {
				ProgressBar60(t, x+268, barY+15, space-width-12, 4, float32(min(1, elapsed/duration)), t.blue)
			}
			if space >= width {
				rightLabel60(times, x+w-168-width, barY+9, width, 12, t.muted, false)
			}
		}
	}
	segmented60(t, []string{"原样", "效果"}, x+w-156, barY, 144, barH, boolInt(!m.plain), func(i int) {
		m.plain = i == 0
		a.requestRebuild()
	})
	return a.stageProgressStyles60(t, x, end+themes.CardGap60, w)
}

var stageProgressThumbs = append(append([][2]string{{"无滑块", "None"}}, leafProgressThumbs...),
	[2]string{"圆点", "Default"}, [2]string{"饼干", "Cookie"}, [2]string{"四叶", "Clover"}, [2]string{"八叶", "Clover8"},
	[2]string{"宝石", "Gem"}, [2]string{"三角", "Triangle"}, [2]string{"五角", "Pentagon"}, [2]string{"十二叶", "Cookie12"})

// stageProgressStyles60 updates the shared style fields used by native cards.
func (a *App) stageProgressStyles60(t *tokens60, x, y, w float32) float32 {
	const pad float32 = 16
	inner := w - 2*pad
	height := 46 + 2*26 + chipGridH60(inner, len(musicBarStyles)) + chipGridH60(inner, len(stageProgressThumbs)) + 2*pad
	card60(t, x, y, w, height, 0)
	top := cardHead60(t, "music_note", "播放进度样式", x, y, w)
	canEdit := a.Connected || a.onCommand != nil
	if a.Connected && a.Win != nil && !a.Win.IsMinimized() {
		previewW := min(inner-148, float32(320))
		if previewW >= 80 {
			a.drawProgressPreview(&a.Palette, x+w-pad-previewW, y+9, previewW, a.islandBool("ProgressBarThumbEnabled", false))
		}
	} else if !canEdit {
		hintW := min(inner-148, float32(280))
		if hintW >= 120 {
			rightLabel60("离线状态 · 连接灵动岛后可调整", x+w-pad-hintW, y+15, hintW, 12, t.muted, false)
		}
	}
	chips := func(title, id string, top float32, options [][2]string, selected string, choose func(string)) float32 {
		label60(title, x+pad, top, 13, t.secondary, 500, inner)
		top += 26
		cols, cell := chipGrid60(inner, len(options))
		for i, opt := range options {
			value := opt[1]
			active := value == selected
			kind := ButtonKindInset
			if active {
				kind = ButtonKindChipOn
			}
			btn := Button60(t, id+value, x+pad+float32(i%cols)*(cell+chipGap60), top+float32(i/cols)*chipPitch60, cell, chipH60, opt[0], "", kind, canEdit, func() { choose(value) }).Label(title + " " + opt[0]).AccessSelected(active)
			if !canEdit {
				btn.Tooltip("连接灵动岛后可切换" + title)
			}
		}
		return top + chipGridH60(inner, len(options))
	}
	top = chips("进度条样式", "stage-bar-", top, musicBarStyles, a.islandString("ProgressBarStyle", "Normal"), func(value string) {
		a.pushNative("ProgressBarStyle", value)
	})
	thumb := "None"
	if a.islandBool("ProgressBarThumbEnabled", false) {
		thumb = a.islandString("ProgressBarThumb", "Pill")
	}
	chips("滑块样式", "stage-thumb-", top+pad, stageProgressThumbs, thumb, func(value string) {
		a.pushNative("ProgressBarThumbSelection", value)
	})
	return y + height
}

// stageControls60 is the card of lyric effects under the stage.
func (a *App) stageControls60(t *tokens60, x, y, w float32, effects [3]bool) (mode, word string, layers lyricLayers60, end float32) {
	const labelW float32 = 76
	m := &a.musicStage
	left, inner := x+16+labelW, w-32-labelW
	lineH, wordH := chipGridH60(inner, len(lineModes60)), chipGridH60(inner, len(wordModes60))
	h := 46 + 50 + 14 + lineH + 14 + wordH + 14 + chipH60 + 16
	card60(t, x, y, w, h, 0)
	top := cardHead60(t, "music_note", "歌词动效", x, y, w)
	hint := "离线试用，不会改动桌面岛"
	if a.Connected {
		hint = "点击即生效"
	}
	label60(hint, x+110, y+15, 12, t.muted, 400, 200)
	Button60(t, "stage-motion", x+w-138, y+8, 130, 30, "光效与动效设置", "", ButtonKindText, true, func() { a.openUnifiedIslandSetting(131) })

	slot := (w - 32) / float32(len(musicOptions60))
	for i, opt := range musicOptions60 {
		i, opt, on, live := i, opt, effects[i], a.Connected
		sx := x + 16 + float32(i)*slot
		toggle60(t, sx, top+13, on, func() {
			m.plain = false
			if live && a.Connected {
				a.pushNative(opt.key, !on)
			} else if !live && !a.Connected {
				v := !on
				m.demo[i] = &v
			}
			a.requestRebuild()
		}).Key("stage-" + opt.key).Label(opt.name).AccessSelected(on)
		label60(opt.name, sx+46, top+16, 13, t.text, 500, slot-52)
	}
	rule60(t, x+16, top+50, w-32)

	cy := top + 64
	row := func(title string) { label60(title, x+16, cy+7, 13, t.secondary, 400, labelW) }
	row("换行")
	mode = a.linePicker60(t, left, cy, inner)
	cy += lineH + 14
	row("逐字")
	word = a.wordPicker60(t, left, cy, inner)
	cy += wordH + 14
	row("粒子")
	layers = a.lyricLayers60(t, left, cy, inner)
	return mode, word, layers, y + h
}

// stageBackdropPair60 缓存预演画布的「清晰桌面壁纸」与同尺寸「真·高斯模糊穿透背板」，
// 用于在毛玻璃/曜光流体材质下做像素级坐标对齐的 Backdrop Blur 真实光学演示。
type stageBackdropPair60 struct {
	sharp *ui.Bitmap
	blur  *ui.Bitmap
	smoke *ui.Bitmap
}

var (
	stageBackdropMu    sync.Mutex
	stageBackdropCache [2]*stageBackdropPair60 // 0=冷调桌面壁纸, 1=暖调桌面壁纸
)

func clearStageBackdropCache60() {
	stageBackdropMu.Lock()
	stageBackdropCache = [2]*stageBackdropPair60{}
	stageBackdropMu.Unlock()
}

func loadDemoWallpaper60(bw, bh int) *image.NRGBA {
	root := assetsRoot()
	if root == "" {
		return nil
	}
	f, err := os.Open(filepath.Join(root, "DemoCover.png"))
	if err != nil {
		return nil
	}
	defer f.Close()
	decoded, err := png.Decode(f)
	if err != nil {
		return nil
	}
	b := decoded.Bounds()
	sw, sh := b.Dx(), b.Dy()
	if sw < 32 || sh < 32 {
		return nil
	}
	// 等比居中裁剪出宽屏风景视窗，保留天空晚霞、山崖纹理与海面明暗对比，最适合直观展现毛玻璃穿透虚化
	targetRatio := float64(bw) / float64(bh)
	cropW, cropH := sw, int(math.Round(float64(sw)/targetRatio))
	if cropH > sh {
		cropH = sh
		cropW = int(math.Round(float64(sh) * targetRatio))
	}
	ox := b.Min.X + (sw-cropW)/2
	// 稍微偏上取景，把夕阳晚霞、悬崖轮廓与海面反光都纳入灵动岛后方视野
	oy := b.Min.Y + int(float64(sh-cropH)*0.10)
	dst := image.NewNRGBA(image.Rect(0, 0, bw, bh))
	for py := 0; py < bh; py++ {
		sy := oy + int(float64(py)*float64(cropH)/float64(bh))
		if sy >= b.Max.Y {
			sy = b.Max.Y - 1
		}
		for px := 0; px < bw; px++ {
			sx := ox + int(float64(px)*float64(cropW)/float64(bw))
			if sx >= b.Max.X {
				sx = b.Max.X - 1
			}
			r16, g16, b16, _ := decoded.At(sx, sy).RGBA()
			dst.SetNRGBA(px, py, color.NRGBA{
				R: uint8(r16 >> 8),
				G: uint8(g16 >> 8),
				B: uint8(b16 >> 8),
				A: 255,
			})
		}
	}
	return dst
}

func getStageBackdrop60(warm bool) *stageBackdropPair60 {
	idx := 0
	if warm {
		idx = 1
	}
	stageBackdropMu.Lock()
	defer stageBackdropMu.Unlock()
	if pair := stageBackdropCache[idx]; pair != nil {
		return pair
	}
	const bw, bh = 960, 392
	var src *image.NRGBA
	if warm {
		src = loadDemoWallpaper60(bw, bh)
	}
	if src == nil {
		src = image.NewNRGBA(image.Rect(0, 0, bw, bh))
		lerpC := func(a, b [3]float64, t float64) [3]float64 {
			t = max(0, min(1, t))
			return [3]float64{a[0] + (b[0]-a[0])*t, a[1] + (b[1]-a[1])*t, a[2] + (b[2]-a[2])*t}
		}
		// 丝滑苹果风极光流体 + 柔和散景光斑（无任何生硬几何方块），兼具高级感与清晰光影穿透对比
		topL, topR, botL, botR := [3]float64{22, 34, 72}, [3]float64{62, 42, 118}, [3]float64{28, 76, 132}, [3]float64{106, 56, 128}
		ribbonA, ribbonB, glowC := [3]float64{110, 212, 255}, [3]float64{248, 152, 218}, [3]float64{186, 234, 255}
		if warm {
			topL, topR, botL, botR = [3]float64{52, 34, 68}, [3]float64{46, 38, 98}, [3]float64{186, 102, 72}, [3]float64{86, 52, 128}
			ribbonA, ribbonB, glowC = [3]float64{255, 194, 122}, [3]float64{192, 146, 255}, [3]float64{255, 226, 184}
		}
		bokehs := [5]struct {
			cx, cy, rx, ry, power float64
			col                   [3]float64
		}{
			{0.28, 0.44, 0.14, 0.28, 0.48, glowC},
			{0.52, 0.52, 0.16, 0.34, 0.42, ribbonA},
			{0.72, 0.46, 0.15, 0.30, 0.44, ribbonB},
			{0.40, 0.72, 0.12, 0.24, 0.36, ribbonB},
			{0.64, 0.26, 0.11, 0.22, 0.34, glowC},
		}
		for py := 0; py < bh; py++ {
			v := float64(py) / float64(bh-1)
			for px := 0; px < bw; px++ {
				u := float64(px) / float64(bw-1)
				c := lerpC(lerpC(topL, topR, u), lerpC(botL, botR, u), v)
				// 三道丝绸极光曲线交织横穿画布中央
				band1 := math.Exp(-math.Pow((v-(0.58-0.28*math.Sin(u*math.Pi*1.15)))/0.11, 2))
				band2 := math.Exp(-math.Pow((v-(0.42+0.25*math.Cos(u*math.Pi*1.30)))/0.095, 2))
				band3 := math.Exp(-math.Pow((v-(0.50+0.14*math.Sin(u*math.Pi*2.1+0.6)))/0.055, 2))
				c = lerpC(c, ribbonA, band1*0.64)
				c = lerpC(c, ribbonB, band2*0.54)
				c = lerpC(c, glowC, band3*0.36)
				// 叠加自然散景光晕
				for _, bk := range bokehs {
					dx := (u - bk.cx) / bk.rx
					dy := (v - bk.cy) / bk.ry
					d2 := dx*dx + dy*dy
					if d2 < 2.2 {
						c = lerpC(c, bk.col, math.Exp(-d2*1.4)*bk.power)
					}
				}
				src.SetNRGBA(px, py, color.NRGBA{
					R: uint8(max(0, min(255, c[0]))),
					G: uint8(max(0, min(255, c[1]))),
					B: uint8(max(0, min(255, c[2]))),
					A: 255,
				})
			}
		}
	}
	pair := &stageBackdropPair60{sharp: ui.NewBitmap(src)}
	if warm {
		pair.blur = ui.NewBitmap(frosted(src, 24, 1))
		pair.smoke = ui.NewBitmap(frosted(src, 14, 1))
	}
	stageBackdropCache[idx] = pair
	return pair
}

// stageActiveMaterial60 解析动效预演当前生效的灵动岛四档原生材质。
// 胶囊态优先读取 ClassicCapsuleMaterial，展开卡读取 IslandMaterial；离线预览允许独立试看材质而不改动本地设置。
func (a *App) stageActiveMaterial60() string {
	m := &a.musicStage
	if !a.Connected {
		if m.materialPreview != "" {
			return normalizeIslandMaterialValue60(m.materialPreview)
		}
	}
	settings := a.settings()
	native := materialSelectedValue60(settings, "IslandMaterial", "LiquidGlass")
	if !m.expandedDemo {
		if v, ok := settings["ClassicCapsuleMaterial"].(string); ok && v != "" {
			native = normalizeIslandMaterialValue60(v)
		}
	}
	if a.Connected && a.onCommand == nil && m.liveMat != "" {
		if native != m.liveMatBase || ui.Current().Now().Sub(m.liveMatAt) > 800*time.Millisecond {
			m.liveMat = ""
		} else {
			return m.liveMat
		}
	}
	return native
}

// drawStageMaterialShell60 在动效预演画布中 1:1 还原四档原生材质的光学层次：
// 1. 凝光视效（LiquidGlass）：同坐标大半径高斯模糊壁纸穿透 + 深色凝光双层混色 + 柔雾内辉光 + 上沿主弧/下沿副弧非对称双弧光边
// 2. 云母材质（MonetFrost）：超大半径柔化壁纸色彩云团 + 深邃温润 Dark Mica Luminosity/Tint 基底 + 克制顶部微光细边
// 3. 流彩渐变（ColorCard）：高饱和三段封面/莫奈渐变卡 + 顶部玻璃反光
// 4. 曜黑哑光（SolidDark）：完全不透背景的纯粹极深黑哑光基底
func drawStageMaterialShell60(p *ui.Painter, r ui.Rect, radius float32, mat string, sceneOffset ui.Point, sceneSize ui.Point, backdrop *stageBackdropPair60, accent, near, far uint32) {
	p.Clip(r, radius, func() {
		drawBackdropBlur := func() {
			if backdrop != nil && backdrop.blur != nil {
				// 精确按画布原坐标对齐绘制模糊壁纸，使胶囊正后方的光带与桌面色块真实柔化穿透进来
				fullScene := ui.Rect{X: r.X - sceneOffset.X, Y: r.Y - sceneOffset.Y, W: sceneSize.X, H: sceneSize.Y}
				p.Image(backdrop.blur, fullScene, ui.Cover)
			}
		}
		switch mat {
		case "LiquidGlass": // 凝光视效：高斯模糊背板 + 深色凝光双层混色膜 + 柔雾内辉光 + 上下非对称凝光微光
			drawBackdropBlur()
			// 等效 Luminosity(0xA4515151) + Overlay(0xB30F0F0F) 的深邃通透凝光叠层
			p.FillGradient(r, ui.LinearGradient{Angle: 180, Stops: []ui.GradientStop{
				{At: 0.00, Color: AlphaCol(0x0D1016, 0.64)},
				{At: 0.50, Color: AlphaCol(0x141822, 0.52)},
				{At: 1.00, Color: AlphaCol(0x090B10, 0.66)},
			}}, 0)
			// 凝光柔雾内辉光（贴近上下沿向中心四次方收束）
			p.FillGradient(r, ui.LinearGradient{Angle: 180, Stops: []ui.GradientStop{
				{At: 0.00, Color: AlphaCol(0xFFFFFF, 0.16)},
				{At: 0.14, Color: AlphaCol(0xF0F6FF, 0.05)},
				{At: 0.50, Color: AlphaCol(0xFFFFFF, 0.00)},
				{At: 0.86, Color: AlphaCol(0xE8F1FF, 0.04)},
				{At: 1.00, Color: AlphaCol(0xFFFFFF, 0.11)},
			}}, 0)
			// 极克制主题色相漫射点缀
			p.FillRadialGradient(ui.Rect{X: r.X - r.W*0.04, Y: r.Y - r.H*0.16, W: r.W * 0.68, H: r.H * 1.32}, ui.RadialGradient{
				Center: ui.Point{X: 0.30, Y: 0.42}, Radius: r.W * 0.44,
				Stops: []ui.GradientStop{
					{At: 0.00, Color: AlphaCol(accent, 0.14)},
					{At: 0.55, Color: AlphaCol(accent, 0.04)},
					{At: 1.00, Color: AlphaCol(accent, 0)},
				},
			}, 0)
		case "MonetFrost": // 云母材质：超大半径柔化桌面壁纸云团 + 深色云母温润炭灰基底 + 顶部轻柔天光漫射
			drawBackdropBlur()
			// 标准 Dark Mica 温润炭灰 Luminosity + Tint 叠层（沉静哑光、透出柔和壁纸色温）
			p.FillGradient(r, ui.LinearGradient{Angle: 180, Stops: []ui.GradientStop{
				{At: 0.00, Color: AlphaCol(0x1E2026, 0.80)},
				{At: 0.52, Color: AlphaCol(0x1B1D23, 0.76)},
				{At: 1.00, Color: AlphaCol(0x181A20, 0.83)},
			}}, 0)
			// 云母顶部极轻天光漫射（无刺眼反光，还原温润石材微光）
			p.FillGradient(r, ui.LinearGradient{Angle: 180, Stops: []ui.GradientStop{
				{At: 0.00, Color: AlphaCol(0xF4F7FF, 0.06)},
				{At: 0.28, Color: AlphaCol(0xF4F7FF, 0.015)},
				{At: 1.00, Color: AlphaCol(0xFFFFFF, 0)},
			}}, 0)
		case "MonetGlass": // 莫奈毛玻璃：大半径磨砂 + 小组件同源莫奈深面纱 + 柔和顶光
			drawBackdropBlur()
			monetBase := mix(accent, 0x1E222E, 0.68)
			p.FillGradient(r, ui.LinearGradient{Angle: 180, Stops: []ui.GradientStop{
				{At: 0.00, Color: AlphaCol(monetBase, 0.72)},
				{At: 0.55, Color: AlphaCol(monetBase, 0.68)},
				{At: 1.00, Color: AlphaCol(mix(monetBase, accent, 0.16), 0.72)},
			}}, 0)
			p.FillGradient(r, ui.LinearGradient{Angle: 180, Stops: []ui.GradientStop{
				{At: 0.00, Color: AlphaCol(0xF6F8FF, 0.07)},
				{At: 0.30, Color: AlphaCol(0xF6F8FF, 0.015)},
				{At: 1.00, Color: AlphaCol(0xFFFFFF, 0)},
			}}, 0)
		case "ColorCard": // 流彩渐变：三段饱满封面/莫奈氛围渐变卡（不透背景）
			midCol := mix(near, far, 0.48)
			p.FillGradient(r, ui.LinearGradient{Angle: 135, Stops: []ui.GradientStop{
				{At: 0.00, Color: Col(mix(near, 0x0B0E18, 0.14))},
				{At: 0.52, Color: Col(mix(midCol, 0x0B0E18, 0.24))},
				{At: 1.00, Color: Col(mix(far, 0x080A12, 0.34))},
			}}, 0)
			p.FillRadialGradient(ui.Rect{X: r.X - r.W*0.1, Y: r.Y - r.H*0.2, W: r.W * 0.8, H: r.H * 1.2}, ui.RadialGradient{
				Center: ui.Point{X: 0.35, Y: 0.35}, Radius: r.W * 0.45,
				Stops: []ui.GradientStop{
					{At: 0.00, Color: AlphaCol(accent, 0.34)},
					{At: 1.00, Color: AlphaCol(accent, 0)},
				},
			}, 0)
			p.FillGradient(r, ui.LinearGradient{Angle: 180, Stops: []ui.GradientStop{
				{At: 0.00, Color: AlphaCol(0xFFFFFF, 0.22)},
				{At: 0.34, Color: AlphaCol(0xFFFFFF, 0.04)},
				{At: 1.00, Color: AlphaCol(0xFFFFFF, 0)},
			}}, 0)
		default: // SolidDark 曜黑哑光：完全遮挡背景的纯粹高对比深黑基底
			p.Fill(r, Col(0x090A0E), 0)
		}
	})
}

func stageMaterialBorder60(mat string) s.Color {
	switch mat {
	case "LiquidGlass":
		return AlphaCol(0xEEF4FF, 0.42)
	case "MonetFrost":
		return AlphaCol(0xE8EEFA, 0.14)
	case "MonetGlass":
		return AlphaCol(0xEEF3FF, 0.22)
	case "ColorCard":
		return AlphaCol(0xFFFFFF, 0.32)
	default:
		return AlphaCol(0xFFFFFF, 0.11)
	}
}

// renderStageLyricLine60 统一渲染胶囊态与展开卡的 8 种换行转场 + 16 种逐字特效，
// 8 秒周期内包含 4.0s（句1→句2）与 7.22s→8.0s（句2→句1）两次丝滑闭环转场，确保任何特效一眼可见。
func renderStageLyricLine60(baseX, baseY, cellW, cellH, fontSize float32, phase float64, wordHighlight bool, mode, word string, primaryInk, accent uint32) {
	first, next := []rune("晚风穿过霓虹夜色"), []rune("星光落在琉璃海面")
	seconds := phase * stageDuration60.Seconds()
	duration := .78
	if mode == "Slide" {
		duration = .62
	}
	fromLine, toLine := first, next
	inTransition := false
	u := 0.0
	if seconds >= 4.0 && seconds < 4.0+duration {
		inTransition = true
		u = (seconds - 4.0) / duration
	} else if seconds >= 4.0+duration && seconds < stageDuration60.Seconds()-duration {
		fromLine = next
	} else if seconds >= stageDuration60.Seconds()-duration {
		fromLine, toLine = next, first
		inTransition = true
		u = (seconds - (stageDuration60.Seconds() - duration)) / duration
	}
	u = min(1., max(0., u))
	mixU := u * u * (3 - 2*u)
	wordProgress := math.Mod(phase*2, 1) * float64(len(first))
	centerX := baseX + float32(len(first)-1)*cellW*0.5

	for i := range fromLine {
		ch := fromLine[i]
		nch := toLine[i]
		ink := primaryInk
		if wordHighlight && float64(i) < wordProgress {
			ink = accent
		}
		glyph := func(r rune, dy, opacity, scale float64) {
			stageWordAt60(r, i, baseX, baseY, cellW, cellH, fontSize, wordProgress, word, ink, accent, dy, opacity, scale)
		}
		switch {
		case !inTransition || mode == "":
			if inTransition {
				glyph(nch, 0, 1, 1)
			} else {
				glyph(ch, 0, 1, 1)
			}
		case mode == "Flip":
			if u >= .5 {
				ch = nch
			}
			glyph(ch, 0, 1, max(.055, math.Abs(math.Cos(math.Pi*u))))
		case mode == "Ink":
			wave := min(1., max(0., mixU*5-math.Abs(float64(i)-3.5)))
			glyph(ch, 0, 1-wave, 1)
			glyph(nch, 0, wave, 1)
		case mode == "Curtain":
			if u < .5 {
				glyph(ch, 0, 1-2*u, 1)
			} else {
				glyph(nch, 0, 2*u-1, .65+.35*(2*u-1))
			}
		case mode == "Wave":
			v := min(1., max(0., u*1.72-float64(i)*.72/7))
			lift := math.Sin(math.Pi * v)
			if v < .5 {
				glyph(ch, -9*lift, 1-.7*lift, 1)
			} else {
				glyph(nch, 9*lift, 1-.7*lift, 1)
			}
		case mode == "Zoom":
			f, scale := 1-u/.36, 1+.18*u/.36
			if u >= .36 {
				ch = nch
				f = (u - .36) / .64
				scale = 1 - .22*(1-f)*(1-f)
			}
			gx := centerX + float32((float64(i)-3.5)*float64(cellW)*scale)
			centered60(string(ch), gx, baseY, cellW, cellH, fontSize, ink, 600).Style(
				s.Opacity(float32(math.Sqrt(max(0, f)))),
				s.ScaleX(float32(scale)),
				s.ScaleY(float32(scale)),
			)
		case mode == "Comet":
			if float64(i)+.5 <= 8*mixU {
				glyph(nch, 0, 1, 1)
			} else {
				glyph(ch, 0, 1-mixU, 1)
			}
			if i < 5 {
				power := 1 - .18*float64(i)
				d := float32(3.6 * power)
				ui.Box().Style(s.Position(s.Absolute), s.Left(baseX+float32(float64(len(first))*float64(cellW)*mixU)-float32(3*i)), s.Top(baseY+cellH*0.68), s.Width(d), s.Height(d), s.Radius(d/2), s.Background(AlphaCol(accent, power*3.4*mixU*(1-mixU)))).IgnoreInput(true)
			}
		case mode == "Scatter":
			if u < .38 {
				glyph(ch, -10*u/.38, 1-u/.38, 1)
			} else {
				glyph(nch, 9*(1-u)/.62, (u-.38)/.62, 1)
			}
			for j := 0; j < 4; j++ {
				xx := baseX + float32(i)*cellW + float32(j*5) + 2
				yy := baseY + cellH*0.48 + float32(2*(j%2)-1)*float32(3+mixU*float64(10+(i*7+j)%14))
				ui.Box().Style(s.Position(s.Absolute), s.Left(xx), s.Top(yy), s.Width(2.2), s.Height(2.2), s.Radius(1.1), s.Background(AlphaCol(accent, 3.4*mixU*(1-mixU)))).IgnoreInput(true)
			}
		default:
			fade := (1 - u) * (1 - u) * (1 - u)
			glyph(ch, -16*(1-fade), fade*fade, 1)
			glyph(nch, 16*fade, 1-fade, 1)
		}
	}
}

// The capsule keeps its 296x60 box: stageWord60 places glyphs at 62+i*21 inside it.
func (a *App) musicScene60(t *tokens60, x, y, w, h float32, phase float64, fx [3]bool, mode, word string, layers lyricLayers60, follow bool) {
	accent, near, far := uint32(0x8FC7FF), uint32(0x3563B8), uint32(0x5B4BB5)
	if fx[1] {
		accent, near, far = 0xFFC98A, 0xD9824E, 0x6A4FB0
	}
	breath := 0.5 + 0.5*math.Sin(phase*math.Pi*4)
	const radius = themes.RadiusInset60
	curMat := a.stageActiveMaterial60()
	backdrop := getStageBackdrop60(true)
	native := a.Connected && a.Win != nil
	if native {
		a.requestMotionFrame60(phase, fx, mode, word, layers, curMat, follow)
	}

	scene := ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h),
		s.Radius(radius), s.Overflow(s.Clip))
	scene.Draw(func(p *ui.Painter, r ui.Rect) {
		p.Clip(r, radius, func() {
			if backdrop != nil && backdrop.sharp != nil {
				p.Image(backdrop.sharp, r, ui.Cover)
			} else {
				p.FillGradient(r, ui.LinearGradient{Angle: 155, Stops: []ui.GradientStop{
					{At: 0, Color: Col(0x1E2744)}, {At: 1, Color: Col(0x4A3368)},
				}}, 0)
			}
		})
	})

	scene.Children(func() {
		// 画布顶部材质快速切换条：直观标注当前材质，并可原地切换四档材质实时对比真实光学差异
		matBarW := min(float32(316), w-24)
		if matBarW >= 220 {
			barX := w - matBarW - 10
			const barY, pillH float32 = 10, 24
			ui.Box().Style(
				s.Position(s.Absolute), s.Left(barX), s.Top(barY), s.Width(matBarW), s.Height(pillH),
				s.Radius(12), s.Background(AlphaCol(0x0B0E17, 0.58)), s.BorderWidth(1), s.BorderColor(AlphaCol(0xFFFFFF, 0.18)),
			).IgnoreInput(true)
			slotW := (matBarW - 6) / float32(len(materialOptions))
			for i, opt := range materialOptions {
				i, opt := i, opt
				active := opt[1] == curMat
				btn := ui.ButtonBase().Key("stage-mat-"+opt[1]).Style(
					s.Position(s.Absolute), s.Left(barX+3+float32(i)*slotW), s.Top(barY+2), s.Width(slotW), s.Height(pillH-4),
					s.Radius(10), s.Justify(s.Center), s.Align(s.Center), s.Cursor(s.CursorPointer),
				).Label("预演材质 " + opt[0]).AccessSelected(active)
				if active {
					btn.Style(s.Background(AlphaCol(0xFFFFFF, 0.24)), s.BorderWidth(1), s.BorderColor(AlphaCol(0xFFFFFF, 0.34)))
				} else {
					btn.Style(s.Background(s.Transparent), s.Hover(s.Background(AlphaCol(0xFFFFFF, 0.12))))
				}
				btn.OnClick(func() {
					if a.Connected {
						a.musicStage.liveMat = opt[1]
						a.musicStage.liveMatBase = curMat
						a.musicStage.liveMatAt = ui.Current().Now()
						for _, key := range islandMaterialKeys60 {
							a.pushNative(key, opt[1])
						}
					} else {
						a.musicStage.materialPreview = opt[1]
					}
					a.requestRebuild()
				})
				ink := uint32(0xD8E1EE)
				wt := 400
				if active {
					ink = 0xFFFFFF
					wt = 600
				}
				btn.Children(func() {
					centered60(opt[0], 0, 0, slotW, pillH-4, 11, ink, wt).IgnoreInput(true)
				})
			}
		}

		// 画布左上角实时动效组合徽章
		statusPill := materialTitle60(curMat) + " · " + lineModeTitle60(mode) + " · " + wordModeTitle60(word)
		if a.musicStage.plain {
			statusPill = materialTitle60(curMat) + " · 原样对照"
		}
		if native {
			if follow {
				statusPill = "跟随播放"
			} else {
				statusPill = "原生示例"
			}
		} else {
			statusPill = "离线示意 · " + statusPill
		}
		pillW := min(min(float32(236), max(float32(120), w-348)), max(float32(108), textWidth60(statusPill, 11)+24))
		if pillW >= 120 {
			ui.Box().Style(
				s.Position(s.Absolute), s.Left(10), s.Top(10), s.Width(pillW), s.Height(24),
				s.Radius(12), s.Background(AlphaCol(0x0B0E17, 0.56)), s.BorderWidth(1), s.BorderColor(AlphaCol(0xFFFFFF, 0.16)),
			).IgnoreInput(true).Children(func() {
				label60(statusPill, 10, 4, 11, 0xE2E8F0, 500, pillW-18).Style(s.Overflow(s.Clip)).IgnoreInput(true)
			})
		}

		if native {
			a.drawMotionFrame60(w, h, backdrop)
			return
		}
		shellBorder := stageMaterialBorder60(curMat)
		primaryInk := uint32(0xFFFFFF)
		secondaryInk := uint32(0xCBD4E1)
		mutedInk := uint32(0xA0ACBE)

		trackTitle := strings.TrimSpace(stateString(a.State, "", "title"))
		trackArtist := strings.TrimSpace(stateString(a.State, "", "artist"))
		if trackTitle == "" {
			trackTitle = "山海之间有一座岛"
			trackArtist = "点屿原声 · 无损音质"
		} else if trackArtist == "" {
			trackArtist = "正在播放 · 动效预演"
		}

		// 展开双栏音乐卡片 1:1 真实形态演示（同步展示四档材质真实穿透效果 + 8 种换行 + 16 种逐字 + 4 种粒子）
		if a.musicStage.expandedDemo {
			cardW := min(float32(520), w-24)
			const cardH float32 = 178
			cx, cy := (w-cardW)/2, (h-cardH)/2+12
			card := ui.Box().Style(
				s.Position(s.Absolute), s.Left(cx), s.Top(cy), s.Width(cardW), s.Height(cardH), s.Radius(28),
				s.Background(s.Transparent), s.BorderWidth(1), s.BorderColor(shellBorder),
				s.Shadow(s.BoxShadow{Y: 14, Blur: 32, Spread: -4, Color: AlphaCol(0x000000, 0.48)}),
			)
			if fx[2] {
				card.Style(s.Shadow(
					s.BoxShadow{X: -2, Y: -1, Blur: 10, Spread: 0, Color: AlphaCol(0x5CA8FF, 0.24+0.10*breath)},
					s.BoxShadow{X: 2, Y: 1, Blur: 10, Spread: 0, Color: AlphaCol(0xB47CFF, 0.22+0.10*breath)},
					s.BoxShadow{Y: 14, Blur: 32, Spread: -4, Color: AlphaCol(0x000000, 0.48)},
				))
			}
			card.Draw(func(p *ui.Painter, r ui.Rect) {
				drawStageMaterialShell60(p, r, 28, curMat, ui.Point{X: cx, Y: cy}, ui.Point{X: w, Y: h}, backdrop, accent, near, far)
			})
			card.Children(func() {
				lyricLayerAmbientPreview60(layers, cardW, cardH, phase*stageDuration60.Seconds())
				splitX := cardW * 0.49
				// 左侧封面 + 歌名 + 进度条 + 播控
				if bmp := a.coverBitmap(); bmp != nil {
					ui.Image(bmp).Fit(ui.Cover).Style(s.Position(s.Absolute), s.Left(18), s.Top(18), s.Width(54), s.Height(54), s.Radius(14),
						s.BorderWidth(1), s.BorderColor(AlphaCol(0xFFFFFF, 0.24)))
				} else {
					ui.Box().Style(s.Position(s.Absolute), s.Left(18), s.Top(18), s.Width(54), s.Height(54), s.Radius(14),
						ui.GradientFill(ui.LinearGradient{Angle: 135, From: Col(near), To: Col(far)})).Children(func() {
						icon60("music_note", 15, 15, 24, 0xFFFFFF)
					})
				}
				label60(trackTitle, 84, 24, 15, primaryInk, 600, splitX-94).Style(s.Overflow(s.Clip))
				label60(trackArtist, 84, 48, 12, secondaryInk, 400, splitX-94).Style(s.Overflow(s.Clip))
				// 进度条
				label60(clock60(phase*215), 18, 92, 11, mutedInk, 500, 38)
				trackCol := AlphaCol(0xFFFFFF, 0.24)
				ui.Box().Style(s.Position(s.Absolute), s.Left(54), s.Top(97), s.Width(splitX-104), s.Height(5), s.Radius(2.5), s.Background(trackCol))
				ui.Box().Style(s.Position(s.Absolute), s.Left(54), s.Top(97), s.Width((splitX-104)*float32(phase)), s.Height(5), s.Radius(2.5), s.Background(Col(accent)))
				rightLabel60("-"+clock60((1-phase)*215), splitX-46, 92, 34, 11, mutedInk, false)
				// 播控图标行
				ctrlIcons := [5]string{"favorite", "skip_previous", "pause", "skip_next", "volume_up"}
				step := (splitX - 36) / 5
				for i, ic := range ctrlIcons {
					sz := float32(18)
					if i == 2 {
						sz = 26
					}
					icon60(ic, 18+float32(i)*step+(step-sz)/2, 126+(28-sz)/2, sz, primaryInk)
				}
				// 中央 1px 一体化分隔发丝线
				divCol := AlphaCol(0xFFFFFF, 0.16)
				ui.Box().Style(s.Position(s.Absolute), s.Left(splitX), s.Top(22), s.Width(1), s.Height(cardH-44), s.Background(divCol))
				// 右侧歌词栏：音律柱 + 上一句 + 真实动效当前句（换行+逐字+粒子）+ 下一句
				rx := splitX + 18
				rw := cardW - splitX - 34
				for i := 0; i < 5; i++ {
					bar := float32(4 + 12*math.Abs(math.Sin(float64(i)*.8+phase*math.Pi*12)))
					ui.Box().Style(s.Position(s.Absolute), s.Left(rx+float32(i)*5), s.Top(28-bar/2), s.Width(2.6), s.Height(bar), s.Radius(1.3), s.Background(Col(accent)))
				}
				icon60("sliders", cardW-36, 20, 16, mutedInk)
				lines := [4]string{"远方灯火微亮在海岸线", "晚风穿过霓虹夜色", "星光落在琉璃海面", "把未完的故事轻轻写下"}
				activeIdx := 1
				if phase >= 0.5 {
					activeIdx = 2
				}
				label60(lines[activeIdx-1], rx, 52, 12.5, mutedInk, 400, rw)
				cellW := min(float32(21), max(float32(16), (rw-4)/8))
				renderStageLyricLine60(rx, 68, cellW, 56, 18, phase, fx[0], mode, word, primaryInk, accent)
				label60(lines[activeIdx+1], rx, 130, 12.5, mutedInk, 400, rw)
			})
			return
		}

		const width = 296
		cx, cy := (w-width)/2, (h-60)/2+10
		isle := ui.Box().Style(
			s.Position(s.Absolute), s.Left(cx), s.Top(cy), s.Width(width), s.Height(60), s.Radius(30),
			s.Background(s.Transparent), s.BorderWidth(1), s.BorderColor(shellBorder),
			s.Shadow(s.BoxShadow{Y: 12, Blur: 28, Spread: -4, Color: AlphaCol(0x000000, 0.42)}),
		)
		if fx[2] {
			isle.Style(s.Shadow(
				s.BoxShadow{X: -2, Y: -1, Blur: 9, Spread: 0, Color: AlphaCol(0x5CA8FF, 0.26+0.10*breath)},
				s.BoxShadow{X: 2, Y: 1, Blur: 9, Spread: 0, Color: AlphaCol(0xB47CFF, 0.24+0.10*breath)},
				s.BoxShadow{Y: 12, Blur: 28, Spread: -4, Color: AlphaCol(0x000000, 0.42)},
			))
		}
		isle.Draw(func(p *ui.Painter, r ui.Rect) {
			drawStageMaterialShell60(p, r, 30, curMat, ui.Point{X: cx, Y: cy}, ui.Point{X: w, Y: h}, backdrop, accent, near, far)
		})
		isle.Children(func() {
			lyricLayerAmbientPreview60(layers, width, 60, phase*stageDuration60.Seconds())
			lyricLayerPreview60(layers, phase*stageDuration60.Seconds())

			if bmp := a.coverBitmap(); bmp != nil {
				ui.Image(bmp).Fit(ui.Cover).Style(s.Position(s.Absolute), s.Left(11), s.Top(9), s.Width(40), s.Height(40), s.Radius(20),
					s.BorderWidth(1), s.BorderColor(AlphaCol(0xFFFFFF, 0.24)))
			} else {
				ui.Box().Style(s.Position(s.Absolute), s.Left(11), s.Top(9), s.Width(40), s.Height(40), s.Radius(20),
					ui.GradientFill(ui.LinearGradient{Angle: 135, From: Col(near), To: Col(far)})).Children(func() {
					icon60("music_note", 12, 12, 16, 0xFFFFFF)
				})
			}

			renderStageLyricLine60(62, 0, 21, 60, 18, phase, fx[0], mode, word, primaryInk, accent)

			for i := 0; i < 5; i++ {
				bar := float32(5 + 15*math.Abs(math.Sin(float64(i)*.7+phase*math.Pi*13)))
				ui.Box().Style(s.Position(s.Absolute), s.Left(246+float32(i)*6), s.Top(29-bar/2), s.Width(3), s.Height(bar), s.Radius(1.5), s.Background(Col(accent)))
			}
		})
	})
}
