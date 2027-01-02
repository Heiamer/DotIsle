package ui

import (
	"bytes"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

func TestMusicStage60Audition(t *testing.T) {
	a, tt := navigationTester60(t)
	a.showIslandGroup60(islandMotionStage60, 0)
	tt.Frame()
	calls := 0
	a.onCommand = func(string, any) { calls++ }
	click := func(label string) {
		t.Helper()
		if err := tt.Click(label); err != nil {
			t.Fatal(err)
		}
		tt.Frame()
	}
	click("音乐光晕")
	if a.musicStage.demo[2] == nil || !*a.musicStage.demo[2] {
		t.Fatal("offline glow not enabled")
	}
	click("原样")
	baseline := bytes.Clone(tt.Image().Pix)
	click("效果")
	if a.musicStage.plain || bytes.Equal(baseline, tt.Image().Pix) {
		t.Fatal("comparison did not change the rendered image")
	}
	tt.Advance(12 * time.Second)
	click("播放示例")
	start := bytes.Clone(tt.Image().Pix)
	tt.Advance(1600 * time.Millisecond)
	tt.Frame()
	if !a.musicStage.playing || a.musicStage.elapsed <= 0 || bytes.Equal(start, tt.Image().Pix) {
		t.Fatal("audition did not animate after an idle period")
	}
	click("暂停示例")
	paused := a.musicStage.elapsed
	tt.Advance(time.Second)
	tt.Frame()
	if a.musicStage.elapsed != paused || a.musicStage.playing {
		t.Fatal("paused audition advanced")
	}
	click("继续示例")
	tt.Advance(9 * time.Second)
	tt.Frame()
	if !a.musicStage.playing || calls != 0 {
		t.Fatal("offline demo must loop smoothly on its own without sending commands")
	}
}

func TestWordMotion60(t *testing.T) {
	a, tt := navigationTester60(t)
	a.showIslandGroup60(islandMotionStage60, 0)
	tt.SetPreferences(ui.Preferences{TextScale: 1})
	tt.Frame()
	a.Scroll[PageIsland60].ScrollTo(0, 280)
	tt.Frame()
	var sent []string
	a.onCommand = func(name string, body any) {
		p := body.(map[string]any)
		if name != "update" || p["key"] != "LyricWordMotion" {
			t.Fatal("word motion changed a different setting")
		}
		sent = append(sent, p["value"].(string))
	}
	pickWord := func(title string) {
		t.Helper()
		if err := tt.Click("选择逐字动效"); err != nil {
			t.Fatal(err)
		}
		tt.Frame()
		if err := tt.Click(title); err != nil {
			t.Fatal(err)
		}
		tt.Frame()
	}
	pickWord("弹跳")
	if a.musicStage.wordPreview != "Bounce" || len(sent) != 0 {
		t.Fatal("offline motion should be preview only")
	}
	a.Connected = true
	a.settings()["LyricTransition"] = "Ink"
	a.settings()["LyricEmojiEnabled"] = true
	a.settings()["LyricSnowEnabled"] = true
	a.Refresh()
	tt.Frame()
	for i, opt := range wordModes60 {
		pickWord(opt.title)
		if len(sent) != i+1 || sent[i] != opt.key {
			t.Fatal("wrong motion", sent)
		}
		a.settings()["LyricWordMotion"] = opt.key
		a.musicStage.elapsed = 4320 * time.Millisecond
		a.musicStage.playing = false
		a.Refresh()
		tt.Frame()
		if opt.key == "Bounce" {
			recordUIFixFrame(t, "word-bounce", tt)
		}
	}
}

func TestStageParticleGlyphAnchor60(t *testing.T) {
	for i := 0; i < 8; i++ {
		x, born := stageBurstAnchor60(float64(i)*.5 + .125)
		if x != 16.5+float64(i)*21 || born != .125 {
			t.Fatalf("wrong emission anchor %d: %.2f at %.3f", i, x, born)
		}
	}
	if x, _ := stageBurstAnchor60(4.125); x != 16.5 {
		t.Fatal("anchor didn't reset on next line")
	}
}

func TestLyricLayers60(t *testing.T) {
	a, tt := navigationTester60(t)
	a.showIslandGroup60(islandMotionStage60, 0)
	tt.SetPreferences(ui.Preferences{TextScale: 1})
	tt.Frame()
	a.Scroll[PageIsland60].ScrollTo(0, 320)
	tt.Frame()
	var keys []string
	a.onCommand = func(name string, raw any) {
		body, ok := raw.(map[string]any)
		if name != "update" || !ok || body["value"] != true {
			t.Fatal("unexpected update", name)
		}
		keys = append(keys, body["key"].(string))
	}
	click := func(name string) {
		t.Helper()
		if err := tt.Click(name); err != nil {
			t.Fatal(err)
		}
		tt.Frame()
	}
	pickParticle := func(name string) {
		t.Helper()
		click("选择氛围粒子")
		click(name)
	}
	for i, opt := range lyricLayerOptions60 {
		pickParticle(opt.title)
		if !a.musicStage.layers[i] || len(keys) != 0 || a.settings()[opt.key] != nil {
			t.Fatal("offline effect leaked into real settings", opt.key)
		}
	}
	a.Scroll[PageIsland60].ScrollTo(0, 0)
	a.musicStage.elapsed = 4390 * time.Millisecond
	a.musicStage.playing = false
	a.Refresh()
	tt.Frame()
	recordUIFixFrame(t, "layer-mix", tt)
	mix := bytes.Clone(tt.Image().Pix)
	click("原样")
	if bytes.Equal(mix, tt.Image().Pix) {
		t.Fatal("plain view did not remove effects")
	}
	a.Connected = true
	a.Scroll[PageIsland60].ScrollTo(0, 320)
	a.Refresh()
	tt.Frame()
	for i, opt := range lyricLayerOptions60 {
		pickParticle(opt.title)
		if len(keys) != i+1 || keys[i] != opt.key {
			t.Fatal("wrong effect update", keys)
		}
	}
}

func TestLyricTransition60(t *testing.T) {
	a, tt := navigationTester60(t)
	a.showIslandGroup60(islandMotionStage60, 0)
	tt.Frame()
	a.Scroll[PageIsland60].ScrollTo(0, 260)
	tt.Frame()
	var sent []string
	a.onCommand = func(name string, body any) {
		payload, ok := body.(map[string]any)
		if !ok || name != "update" || payload["key"] != "LyricTransition" {
			t.Fatalf("unexpected command %s", name)
		}
		sent = append(sent, payload["value"].(string))
	}
	selectMode := func(label string) {
		t.Helper()
		if err := tt.Click(label); err != nil {
			t.Fatal(err)
		}
		tt.Frame()
	}
	pickLine := func(label string) {
		t.Helper()
		selectMode("选择换行动效")
		selectMode(label)
	}
	pickLine("星散")
	if len(sent) != 0 || a.musicStage.preview != "Scatter" || a.settings()["LyricTransition"] != nil {
		t.Fatal("offline choice must not write to settings")
	}
	a.Connected = true
	a.Refresh()
	tt.Frame()
	for i, label := range []string{"星散", "潮墨", "翻页", "启幕", "风弦", "推镜", "流萤", "轻移"} {
		pickLine(label)
		want := []string{"Scatter", "Ink", "Flip", "Curtain", "Wave", "Zoom", "Comet", "Slide"}[i]
		if len(sent) != i+1 || sent[i] != want {
			t.Fatalf("%s sent %v", label, sent)
		}
		a.settings()["LyricTransition"] = want
		a.musicStage.elapsed = 4176 * time.Millisecond
		a.musicStage.start = time.Time{}
		a.Refresh()
		tt.Frame()
		recordUIFixFrame(t, "lyric-"+want, tt)
	}
	a.navigate(PageWidgets)
	tt.Frame()
	tt.Advance(time.Second)
	tt.Frame()
	recordUIFixFrame(t, "widget-library", tt)
	selectMode("wl-cat-效率与日程")
	if a.widgetLibraryCategory() != "效率与日程" {
		t.Fatal("category selection was lost")
	}
}

func TestMusicStage60LiveControls(t *testing.T) {
	a, tt := navigationTester60(t)
	a.showIslandGroup60(islandMotionStage60, 0)
	a.Connected = true
	calls := 0
	for _, opt := range musicOptions60 {
		a.settings()[opt.key] = opt.initial
		a.onCommand = func(name string, raw any) {
			calls++
			payload := raw.(map[string]any)
			if name != "update" || payload["key"] != opt.key || payload["value"] != !opt.initial || len(payload) != 2 {
				t.Fatalf("unexpected update: %s %v", name, payload)
			}
		}
		a.Refresh()
		tt.Frame()
		if err := tt.Click(opt.name); err != nil {
			t.Fatal(err)
		}
	}
	if calls != len(musicOptions60) {
		t.Fatalf("expected one native request per switch, got %d", calls)
	}
}

func TestMusicStage60Layout(t *testing.T) {
	for _, mode := range []string{"Light", "Dark"} {
		a, tt := navigationTester60(t)
		a.Connected = true
		a.settings()["SettingsTheme"] = mode
		a.settings()["WordHighlight"] = true
		a.settings()["LyricColorFromCover"] = true
		a.settings()["MusicGlowEnabled"] = true
		a.Refresh()
		tt.Frame()
		recordUIFixFrame(t, "stage-"+mode, tt)
		for _, page := range []string{"功能中心", "通用设置", "灵动岛"} {
			if err := tt.Click(page); err != nil {
				t.Fatal(err)
			}
			tt.Frame()
			tt.Advance(time.Second)
			tt.Frame()
			recordUIFixFrame(t, page+"-"+mode, tt)
		}
	}
	a, _ := navigationTester60(t)
	a.showIslandGroup60(islandMotionStage60, 0)
	tt := ui.NewTester(a.View, 680, 760)
	tt.SetPreferences(ui.Preferences{HighContrast: true, ReduceMotion: true, TextScale: 1})
	tt.Frame()
	a.Scroll[PageIsland60].ScrollTo(0, 260)
	tt.Frame()
	play, ok := tt.Find("暂停示例")
	if !ok {
		play, ok = tt.Find("播放示例")
	}
	glow, found := tt.Find("音乐光晕")
	if !ok || !found || glow.Y < play.Y+play.H || glow.X+glow.W > 680 {
		t.Fatalf("narrow controls overlap or clip: %v %v", play, glow)
	}
	recordUIFixFrame(t, "stage-narrow", tt)
}

func TestAllControlCenterEnumsMatchNativeContract(t *testing.T) {
	validLines := map[string]bool{
		"Slide": true, "Scatter": true, "Ink": true, "Flip": true,
		"Curtain": true, "Wave": true, "Zoom": true, "Comet": true,
	}
	validWords := map[string]bool{
		"None": true, "Bounce": true, "Wave": true, "Pop": true, "Flip": true,
		"Swing": true, "Glow": true, "Stretch": true, "Kick": true, "Tilt": true,
		"Squeeze": true, "Drop": true, "Shake": true, "Typewriter": true,
		"JumpIn": true, "WipeIn": true, "FadeIn": true,
	}
	validBars := map[string]bool{
		"Normal": true, "Wavy": true, "Rounded": true, "Thin": true,
		"Thick": true, "Gradient": true, "Segmented": true, "Dots": true,
	}
	validThumbs := map[string]bool{
		"None": true, "Default": true, "Circle": true, "Square": true, "Pill": true,
		"Diamond": true, "Flower": true, "Heart": true, "Cookie": true, "Puffy": true,
		"Clover": true, "Clover8": true, "Gem": true, "Triangle": true,
		"Pentagon": true, "Cookie12": true, "Clam": true,
	}
	for _, p := range motionPresets60 {
		if !validLines[p.line] {
			t.Fatalf("preset %s has invalid LyricTransition %q", p.key, p.line)
		}
		if !validWords[p.word] {
			t.Fatalf("preset %s has invalid LyricWordMotion %q", p.key, p.word)
		}
		if !validBars[p.bar] {
			t.Fatalf("preset %s has invalid ProgressBarStyle %q", p.key, p.bar)
		}
		if !validThumbs[p.thumb] {
			t.Fatalf("preset %s has invalid ProgressBarThumbSelection %q", p.key, p.thumb)
		}
	}
	for _, opt := range musicBarStyles {
		if !validBars[opt[1]] {
			t.Fatalf("musicBarStyles has invalid bar style %q", opt[1])
		}
	}
	for _, opt := range stageProgressThumbs {
		if !validThumbs[opt[1]] {
			t.Fatalf("stageProgressThumbs has invalid thumb %q", opt[1])
		}
	}
	// 确认隐藏后显示不再包含已删除的 Mini 选项
	a, tt := navigationTester60(t)
	a.showIslandGroup60(2, 0)
	a.interactionMoreOpen60 = true
	a.Refresh()
	tt.Frame()
	if tt.HasText("Mini") {
		t.Fatal("隐藏后显示仍残留已删除的 Mini 选项")
	}
}
