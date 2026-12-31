package ui

import (
	"encoding/json"
	"image"
	"sync"
	"time"

	"dotisle/settings/desktop"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type widgetPreviewKey struct {
	kind, size, material, source, glassSig, cardColor string
	opacity                                           float64
	revision                                          float64
	dark                                              bool
}

const widgetPreviewFailBackoff = 8 * time.Second

// widgetPreviewRefreshInterval 返回预览缓存的有效期：渲染失败（位图为空）使用 8 秒短退避，
// 实时摆放小组件 15 秒刷新，静态样板 5 分钟刷新。
func widgetPreviewRefreshInterval(result widgetPreviewResult, cached, liveSource bool) time.Duration {
	if cached && result.bitmap == nil {
		return widgetPreviewFailBackoff
	}
	if liveSource {
		return 15 * time.Second
	}
	return 5 * time.Minute
}

// mergeWidgetPreviewSnapshot 将实时玻璃与深浅色覆盖配置合并进样板快照，
// 对顶层 settings 对象执行键级深合并，避免整对象覆盖导致样板自带配置丢失。
func mergeWidgetPreviewSnapshot(baseRaw, overlayRaw json.RawMessage) json.RawMessage {
	if len(overlayRaw) <= 2 || len(baseRaw) <= 2 {
		return baseRaw
	}
	var merged map[string]any
	var overlay map[string]any
	if json.Unmarshal(baseRaw, &merged) != nil || json.Unmarshal(overlayRaw, &overlay) != nil {
		return baseRaw
	}
	for k, v := range overlay {
		if k == "settings" {
			if baseSettings, okBase := merged["settings"].(map[string]any); okBase {
				if overSettings, okOver := v.(map[string]any); okOver {
					for sk, sv := range overSettings {
						baseSettings[sk] = sv
					}
					merged["settings"] = baseSettings
					continue
				}
			}
		}
		merged[k] = v
	}
	if patched, err := json.Marshal(merged); err == nil {
		return json.RawMessage(patched)
	}
	return baseRaw
}

type widgetPreviewResult struct {
	bitmap *ui.Bitmap
	at     time.Time
}

type widgetPreviewJob struct {
	slot      string
	key       widgetPreviewKey
	gen       uint64
	placement map[string]any
	// payloadJSON 为非样板实时快照预先剥离出的轻量子集（<1KB），
	// 样板卡片则走 exampleSnapshot 并在后台仅序列化一次，彻底消除主线程 50 次大对象 Marshal 卡顿与 data race。
	snapshotJSON json.RawMessage
	example      bool
	exampleSnap  map[string]any
}

type widgetPreviewScheduler struct {
	mu          sync.Mutex
	queue       []widgetPreviewJob
	inFlight    map[widgetPreviewKey]bool
	running     bool
	gen         uint64
	exampleDay  string
	exampleJSON json.RawMessage
}

func (s *widgetLibraryState) scheduler() *widgetPreviewScheduler {
	if s.sched == nil {
		s.sched = &widgetPreviewScheduler{
			inFlight: make(map[widgetPreviewKey]bool),
		}
	}
	return s.sched
}

// slotSig 为每张小组件卡片提供独立局部刷新信号，避免任一预览图加载完毕触发全部 50+ 卡片重建。
func (s *widgetLibraryState) slotSig(slot string) *ui.Signal[uint64] {
	if s.slotSigs == nil {
		s.slotSigs = make(map[string]*ui.Signal[uint64])
	}
	sig := s.slotSigs[slot]
	if sig == nil {
		sig = ui.NewSignal(uint64(0))
		s.slotSigs[slot] = sig
	}
	return sig
}

func (s *widgetLibraryState) bumpSlot(slot string) {
	if s.slotSigs == nil {
		return
	}
	if sig := s.slotSigs[slot]; sig != nil {
		sig.Set(sig.Peek() + 1)
	}
}

func previewSource(snapshot map[string]any, kind string) map[string]any {
	items, _ := snapshot["desktopWidgets"].([]any)
	for _, item := range items {
		widget, _ := item.(map[string]any)
		if widget["kind"] == kind && stateString(widget, "", "id") != "" {
			return widget
		}
	}
	return nil
}

func (a *App) previewContent(kind string) (map[string]any, map[string]any, bool) {
	if source := previewSource(a.State, kind); source != nil {
		return a.State, source, false
	}
	// 纯时间/静态日历类直接展示真实系统时间；其余组件在未摆放或暂无实时数据时自动使用隔离的精装样板数据（带「示例」标记），
	// 让组件库中所有 50 款卡片呈现完整精致观感而非空态毛坯。
	switch kind {
	case "clock", "analogClock", "glassClock", "squareClock", "moonPhase",
		"lunarCalendar", "yearProgress", "uptime", "quickToggle", "shortcuts", "quickDock":
		return a.State, nil, false
	default:
		examples := a.widgetGalleryExamples(time.Now()).State
		return examples, previewSource(examples, kind), true
	}
}

// cancelPendingWidgetPreviews 仅丢弃尚未开始的旧预览排队任务并推进代际号，
// 保留已有缓存以便用户来回切换材质或尺寸时瞬间命中、0ms 秒切。
func (a *App) cancelPendingWidgetPreviews() {
	if a.widgetLibrary == nil {
		return
	}
	a.widgetLibrary.previewGen++
	a.widgetLibrary.pending = false
	if a.widgetLibrary.sched != nil {
		sc := a.widgetLibrary.sched
		sc.mu.Lock()
		sc.gen = a.widgetLibrary.previewGen
		sc.queue = nil
		clear(sc.inFlight)
		sc.mu.Unlock()
	}
}

func (a *App) clearWidgetPreviewCache() {
	if a.widgetLibrary == nil {
		return
	}
	a.cancelPendingWidgetPreviews()
	a.widgetLibrary.previews = nil
	clear(a.widgetLibrary.slotSigs)
	if a.widgetLibrary.sched != nil {
		sc := a.widgetLibrary.sched
		sc.mu.Lock()
		sc.exampleDay = ""
		sc.exampleJSON = nil
		sc.mu.Unlock()
	}
}

// refreshVisibleWidgetPreviews 在深浅色主题切换时取消旧排队任务并触发当前可见预览槽位按新主题重新渲染，
// 同时保留旧主题缓存以便来回切换主题时直接命中。
func (a *App) refreshVisibleWidgetPreviews() {
	if a.widgetLibrary == nil {
		return
	}
	a.cancelPendingWidgetPreviews()
	for slot := range a.widgetLibrary.slotSigs {
		a.widgetLibrary.bumpSlot(slot)
	}
}

// previewGlassSignature 提取影响卡片静态预览视觉的全局参数（主题与圆角对全材质生效，
// 折射/模糊/染色等光学参数仅对液态玻璃与莫奈毛玻璃生效），保证切主题与切材质 0ms 精准刷新且缓存互不污染。
func (a *App) previewGlassSignature(material string) string {
	cfg := a.widgetGlassSettings()
	subset := map[string]any{
		"cornerPreset": cfg["cornerPreset"],
		"widgetTheme":  cfg["widgetTheme"],
	}
	if material == "liquidGlass" || material == "monetFrost" {
		subset["refraction"] = cfg["refraction"]
		subset["dispersion"] = cfg["dispersion"]
		subset["blur"] = cfg["blur"]
		subset["saturation"] = cfg["saturation"]
		subset["specularAngle"] = cfg["specularAngle"]
		subset["tintStrength"] = cfg["tintStrength"]
		subset["borderEnabled"] = cfg["borderEnabled"]
	}
	if raw, err := json.Marshal(subset); err == nil {
		return string(raw)
	}
	return ""
}

// buildLightLiveSnapshot 为实时预览构建极简只读 JSON 快照（仅含必要字段），
// 既避免主线程序列化几十 KB 完整 a.State，又彻底杜绝后台读取 a.State 的并发数据竞争。
func (a *App) buildLightLiveSnapshot(id string) json.RawMessage {
	mini := map[string]any{
		"settingsDark": a.Prefs.Dark,
		"settings": map[string]any{
			"DesktopWidgetGlass": a.widgetGlassSettings(),
			"SettingsTheme":      map[bool]string{true: "Dark", false: "Light"}[a.Prefs.Dark],
		},
	}
	if a.State != nil {
		if sm, ok := a.State["systemMetrics"]; ok {
			mini["systemMetrics"] = sm
		}
		if wd, ok := a.State["widgetData"].(map[string]any); ok && id != "" {
			if one, exists := wd[id]; exists {
				mini["widgetData"] = map[string]any{id: one}
			}
		}
		if ts, ok := a.State["timers"]; ok {
			mini["timers"] = ts
		}
		if todos, ok := a.State["todos"]; ok {
			mini["todos"] = todos
		}
		if track, ok := a.State["media"]; ok {
			mini["media"] = track
		}
	}
	raw, err := json.Marshal(mini)
	if err != nil {
		return json.RawMessage("{}")
	}
	return json.RawMessage(raw)
}

func (a *App) nativeWidgetPreview(kind, size string, x, y, w, h float32) bool {
	return a.widgetPreviewWithMaterial(kind, size, a.widgetLibraryMaterial(), x, y, w, h)
}

func (a *App) enqueueWidgetPreview(state *widgetLibraryState, job widgetPreviewJob) {
	sc := state.scheduler()
	sc.mu.Lock()
	if job.gen < sc.gen || sc.inFlight[job.key] {
		sc.mu.Unlock()
		return
	}
	sc.inFlight[job.key] = true
	sc.queue = append(sc.queue, job)
	needStart := !sc.running
	if needStart {
		sc.running = true
	}
	sc.mu.Unlock()

	if !needStart {
		return
	}
	a.startAsync(func() {
		a.runWidgetPreviewWorker(state, sc)
	}, func(any) {
		sc.mu.Lock()
		sc.running = false
		sc.queue = nil
		clear(sc.inFlight)
		sc.mu.Unlock()
	})
}

func (a *App) runWidgetPreviewWorker(state *widgetLibraryState, sc *widgetPreviewScheduler) {
	for {
		sc.mu.Lock()
		var job widgetPreviewJob
		hasJob := false
		for len(sc.queue) > 0 {
			cand := sc.queue[0]
			sc.queue = sc.queue[1:]
			if cand.gen != sc.gen {
				delete(sc.inFlight, cand.key)
				continue
			}
			job = cand
			hasJob = true
			break
		}
		if !hasJob {
			sc.running = false
			sc.mu.Unlock()
			return
		}
		sc.mu.Unlock()

		// 在后台线程拼装最终请求 JSON，样板快照按日只序列化一次并注入最新玻璃/主题参数。
		var snapRaw json.RawMessage
		if job.example {
			today := time.Now().Format("2006-01-02")
			sc.mu.Lock()
			cachedSnap := sc.exampleJSON
			cachedDay := sc.exampleDay
			sc.mu.Unlock()
			if cachedDay != today || len(cachedSnap) == 0 {
				if rawSnap, mErr := json.Marshal(job.exampleSnap); mErr == nil {
					cachedSnap = json.RawMessage(rawSnap)
					sc.mu.Lock()
					sc.exampleDay = today
					sc.exampleJSON = cachedSnap
					sc.mu.Unlock()
				}
			}
			snapRaw = mergeWidgetPreviewSnapshot(cachedSnap, job.snapshotJSON)
		} else {
			snapRaw = job.snapshotJSON
		}

		payload, err := json.Marshal(map[string]any{
			"placement": job.placement,
			"snapshot":  snapRaw,
		})

		// 若排队或序列化期间用户已切换材质/尺寸，直接跳过昂贵的原生渲染调用。
		sc.mu.Lock()
		stale := job.gen != sc.gen
		sc.mu.Unlock()
		if stale {
			sc.mu.Lock()
			delete(sc.inFlight, job.key)
			sc.mu.Unlock()
			continue
		}

		var decoded image.Image
		if err == nil {
			if img, pErr := desktop.Preview(json.RawMessage(payload)); pErr == nil && img != nil {
				decoded = img
			}
		}

		sc.mu.Lock()
		delete(sc.inFlight, job.key)
		stillCurrent := job.gen == sc.gen
		sc.mu.Unlock()

		// 回到 UI 主线程构造 GPU Bitmap 并写入 260 槽缓存，仅刷新该单张卡片的局部信号。
		a.applyAsyncQuiet(func() {
			if a.Win == nil || !a.centerVisible {
				return
			}
			if state.previews == nil {
				state.previews = make(map[widgetPreviewKey]widgetPreviewResult, 64)
			}
			for old := range state.previews {
				if old.source == job.key.source && old.size == job.key.size && old.material == job.key.material && old.glassSig == job.key.glassSig && old.cardColor == job.key.cardColor && old.dark == job.key.dark && old != job.key {
					delete(state.previews, old)
				}
			}
			if len(state.previews) >= 260 {
				var oldest widgetPreviewKey
				var at time.Time
				for old, entry := range state.previews {
					if at.IsZero() || entry.at.Before(at) {
						oldest, at = old, entry.at
					}
				}
				delete(state.previews, oldest)
			}
			var bmp *ui.Bitmap
			if decoded != nil {
				bmp = ui.NewBitmap(decoded)
			}
			state.previews[job.key] = widgetPreviewResult{
				bitmap: bmp,
				at:     time.Now(),
			}
			if stillCurrent {
				state.bumpSlot(job.slot)
			}
		})
	}
}

func (a *App) widgetPreviewWithMaterial(kind, size, material string, x, y, w, h float32) bool {
	state := a.widgetLibraryState()
	snapshot, source, example := a.previewContent(kind)
	id := stateString(source, "library-"+kind, "id")
	revision, _ := source["revision"].(float64)
	glassSig := a.previewGlassSignature(material)
	cardColor := ""
	if material == "colorCard" {
		cardColor = a.widgetLibraryCardColor(kind)
	}
	key := widgetPreviewKey{kind, size, material, id, glassSig, cardColor, a.widgetLibraryOpacity(), revision, a.Prefs.Dark}
	slot := kind + ":" + size + ":" + material
	slotSig := state.slotSig(slot)
	ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h)).IgnoreInput(true).Children(func() {
		ui.Dynamic(func() {
			_ = slotSig.Get()
			result, cached := state.previews[key]
			if result.bitmap != nil {
				ui.Image(result.bitmap).Fit(ui.Contain).Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(w), s.Height(h)).IgnoreInput(true)
			} else {
				label := "正在加载预览…"
				if cached {
					label = "预览不可用"
				}
				CenteredText(label, 0, 0, w, h, 12, theme60(&a.Palette).secondary, false).IgnoreInput(true)
			}
			refresh := widgetPreviewRefreshInterval(result, cached, source != nil && !example)
			if a.Win == nil || (cached && time.Since(result.at) < refresh) {
				return
			}
			placement := map[string]any{
				"id":       id,
				"kind":     kind,
				"size":     size,
				"x":        0,
				"y":        0,
				"material": key.material,
				"opacity":  key.opacity,
			}
			var cfgClone map[string]any
			if config, ok := source["config"].(map[string]any); ok {
				cfgClone = cloneMapShallow(config)
			}
			if cardColor != "" {
				if cfgClone == nil {
					cfgClone = map[string]any{}
				}
				cfgClone["cardColor"] = cardColor
			}
			if cfgClone != nil {
				placement["config"] = cfgClone
			}
			var snapJSON json.RawMessage
			if example {
				// 仅序列化轻量的主题与玻璃覆盖配置（约 200B）
				if raw, err := json.Marshal(map[string]any{
					"settingsDark": a.Prefs.Dark,
					"settings": map[string]any{
						"DesktopWidgetGlass": a.widgetGlassSettings(),
						"SettingsTheme":      map[bool]string{true: "Dark", false: "Light"}[a.Prefs.Dark],
					},
				}); err == nil {
					snapJSON = json.RawMessage(raw)
				}
			} else {
				snapJSON = a.buildLightLiveSnapshot(id)
			}
			a.enqueueWidgetPreview(state, widgetPreviewJob{
				slot:         slot,
				key:          key,
				gen:          state.previewGen,
				placement:    placement,
				snapshotJSON: snapJSON,
				example:      example,
				exampleSnap:  snapshot,
			})
		})
	})
	return example
}

func cloneMapShallow(src map[string]any) map[string]any {
	if src == nil {
		return nil
	}
	dst := make(map[string]any, len(src))
	for k, v := range src {
		dst[k] = v
	}
	return dst
}
