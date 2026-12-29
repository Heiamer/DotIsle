package ui

import (
	"context"
	"encoding/json"
	"errors"
	"image"
	"image/color"
	"os"
	"strings"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

// TestBatchESliderSignalReactiveUpdate 验证通用 Slider、Seekbar 与子页 leafSettingsSlider
// 通过 Signal 绑定实时响应拖动进度与按压态变化，无需整页重建即可更新视觉与状态。
func TestBatchESliderSignalReactiveUpdate(t *testing.T) {
	a := newTestApp(t)
	p := a.Palette
	delete(sliderDrags, "batch-e-slider")
	delete(sliderDrags, "batch-e-seek")
	delete(leafSliders, "batch-e-leaf")
	defer func() {
		delete(sliderDrags, "batch-e-slider")
		delete(sliderDrags, "batch-e-seek")
		delete(leafSliders, "batch-e-leaf")
	}()

	var committedSlider, committedSeek, committedLeaf float64
	tt := ui.NewTester(func() {
		Slider(&p, "batch-e-slider", 10, 10, 200, 28, 0.2, true, func(v float64) { committedSlider = v })
		Seekbar(&p, "batch-e-seek", 10, 50, 200, 28, 0.3, true, func(v float64) { committedSeek = v })
		leafSettingsSlider(&p, "子页滑块", "batch-e-leaf", 10, 90, 200, 0, 100, 25, func(v float64) { committedLeaf = v })
	}, 300, 160)
	tt.Frame()

	st := sliderDrags["batch-e-slider"]
	if st == nil || st.fracSig == nil || st.pressedSig == nil {
		t.Fatal("Slider 未初始化响应式 fracSig / pressedSig")
	}
	seekSt := sliderDrags["batch-e-seek"]
	if seekSt == nil || seekSt.fracSig == nil || seekSt.pressedSig == nil {
		t.Fatal("Seekbar 未初始化响应式 fracSig / pressedSig")
	}
	leafSt := leafSliders["batch-e-leaf"]
	if leafSt == nil || leafSt.fracSig == nil || leafSt.pressedSig == nil {
		t.Fatal("leafSettingsSlider 未初始化持久化 fracSig / pressedSig")
	}

	// 不重建视图树，直接更新 Signal 模拟拖动与按压态切换，验证响应式 Effect 与样式渲染不崩溃且即时同步。
	beforeImg := tt.Image()
	st.pressedSig.Set(true)
	st.fracSig.Set(0.85)
	seekSt.pressedSig.Set(true)
	seekSt.fracSig.Set(0.90)
	leafSt.pressedSig.Set(true)
	leafSt.fracSig.Set(0.75)
	tt.Frame()
	afterImg := tt.Image()

	if st.frac != 0.85 {
		t.Fatalf("Slider frac 未随 fracSig 实时同步：got=%v, want=0.85", st.frac)
	}
	if seekSt.frac != 0.90 {
		t.Fatalf("Seekbar frac 未随 fracSig 实时同步：got=%v, want=0.90", seekSt.frac)
	}
	if leafSt.frac != 0.75 {
		t.Fatalf("leafSettingsSlider frac 未随 fracSig 实时同步：got=%v, want=0.75", leafSt.frac)
	}
	if beforeImg != nil && afterImg != nil && imagesIdentical(beforeImg, afterImg) {
		t.Fatal("Signal 更新后滑块画面未实时变化")
	}
	_ = committedSlider
	_ = committedSeek
	_ = committedLeaf
}

func imagesIdentical(a, b image.Image) bool {
	if a.Bounds() != b.Bounds() {
		return false
	}
	bnds := a.Bounds()
	for y := bnds.Min.Y; y < bnds.Max.Y; y += 2 {
		for x := bnds.Min.X; x < bnds.Max.X; x += 2 {
			r1, g1, b1, a1 := a.At(x, y).RGBA()
			r2, g2, b2, a2 := b.At(x, y).RGBA()
			if r1 != r2 || g1 != g2 || b1 != b2 || a1 != a2 {
				return false
			}
		}
	}
	return true
}

// TestBatchEWidgetPreviewThemeBackoffAndDeepMerge 验证小组件预览主题键隔离、
// 渲染失败短退避（8 秒）、样板 settings 键级深合并以及 toggleDark 刷新可见槽位。
func TestBatchEWidgetPreviewThemeBackoffAndDeepMerge(t *testing.T) {
	// 1. 缓存键深浅色隔离
	lightKey := widgetPreviewKey{kind: "clock", size: "small", material: "liquidGlass", source: "library-clock", opacity: 1, dark: false}
	darkKey := widgetPreviewKey{kind: "clock", size: "small", material: "liquidGlass", source: "library-clock", opacity: 1, dark: true}
	if lightKey == darkKey {
		t.Fatal("widgetPreviewKey 未按 dark 主题隔离")
	}

	// 2. 失败短退避 vs 正常缓存刷新周期
	if got := widgetPreviewRefreshInterval(widgetPreviewResult{bitmap: nil, at: time.Now()}, true, false); got != widgetPreviewFailBackoff {
		t.Fatalf("失败空位图退避时间 = %v, want %v", got, widgetPreviewFailBackoff)
	}
	if widgetPreviewFailBackoff < 5*time.Second || widgetPreviewFailBackoff > 10*time.Second {
		t.Fatalf("失败退避时间超出 5-10 秒范围：%v", widgetPreviewFailBackoff)
	}
	img := image.NewRGBA(image.Rect(0, 0, 2, 2))
	img.Set(0, 0, color.RGBA{R: 255, A: 255})
	if got := widgetPreviewRefreshInterval(widgetPreviewResult{bitmap: &ui.Bitmap{}, at: time.Now()}, true, false); got != 5*time.Minute {
		t.Fatalf("静态样板成功缓存刷新周期 = %v, want 5m", got)
	}
	if got := widgetPreviewRefreshInterval(widgetPreviewResult{bitmap: &ui.Bitmap{}, at: time.Now()}, true, true); got != 15*time.Second {
		t.Fatalf("实时小组件成功缓存刷新周期 = %v, want 15s", got)
	}

	// 3. settings 键级深合并（保留样板自带键，同时覆写新主题与玻璃参数）
	base := json.RawMessage(`{"settingsDark":false,"settings":{"WeatherCity":"上海","TempUnit":"C","SettingsTheme":"Light"},"todos":[{"id":"1"}]}`)
	overlay := json.RawMessage(`{"settingsDark":true,"settings":{"SettingsTheme":"Dark","DesktopWidgetGlass":{"blur":18}}}`)
	mergedRaw := mergeWidgetPreviewSnapshot(base, overlay)
	var merged map[string]any
	if err := json.Unmarshal(mergedRaw, &merged); err != nil {
		t.Fatalf("合并后 JSON 非法: %v", err)
	}
	if merged["settingsDark"] != true {
		t.Fatalf("settingsDark 未覆盖为 true: %#v", merged["settingsDark"])
	}
	settingsMap, _ := merged["settings"].(map[string]any)
	if settingsMap["WeatherCity"] != "上海" || settingsMap["TempUnit"] != "C" {
		t.Fatalf("样板原有 settings 键被浅合并覆盖丢失: %#v", settingsMap)
	}
	if settingsMap["SettingsTheme"] != "Dark" {
		t.Fatalf("SettingsTheme 未更新为 Dark: %#v", settingsMap)
	}
	if _, ok := settingsMap["DesktopWidgetGlass"].(map[string]any); !ok {
		t.Fatalf("DesktopWidgetGlass 未合并写入: %#v", settingsMap)
	}

	// 4. toggleDark 按需刷新可见预览槽位且不清空另一主题缓存
	a := newTestApp(t)
	st := a.widgetLibraryState()
	st.previews = map[widgetPreviewKey]widgetPreviewResult{lightKey: {at: time.Now()}}
	sig := st.slotSig("clock:small:liquidGlass")
	beforeBump := sig.Peek()
	a.toggleDark()
	if sig.Peek() != beforeBump+1 {
		t.Fatalf("toggleDark 未刷新可见预览槽位信号: before=%d after=%d", beforeBump, sig.Peek())
	}
	if _, ok := st.previews[lightKey]; !ok {
		t.Fatal("toggleDark 不应粗暴清空另一主题的隔离缓存")
	}
}

// TestBatchELocalizeIPCError 验证底层英文 IPC 错误统一映射为规范中文提示。
func TestBatchELocalizeIPCError(t *testing.T) {
	cases := []struct {
		err  error
		want string
	}{
		{context.DeadlineExceeded, "通信超时"},
		{os.ErrNotExist, "未连接到灵动岛主程序"},
		{errors.New("open \\\\.\\pipe\\dotisle: The system cannot find the file specified."), "未连接到灵动岛主程序"},
		{errors.New("write pipe: broken pipe"), "连接已中断"},
		{errors.New("Access is denied."), "无权访问"},
		{errors.New("自定义中文错误"), "自定义中文错误"},
	}
	for _, tc := range cases {
		got := localizeIPCError(tc.err)
		if !strings.Contains(got, tc.want) {
			t.Errorf("localizeIPCError(%v) = %q, want substring %q", tc.err, got, tc.want)
		}
	}
}

// TestBatchESearchGatingAndPaths 验证扩展搜索受 hubModuleEnabled 门禁过滤，
// 残留“布局编辑器”已清理，手势教程路径统一为“灵动岛 → 高级设置 → 多屏与交互”。
func TestBatchESearchGatingAndPaths(t *testing.T) {
	for step, cp := range practicePrompts {
		if strings.Contains(cp.proTip, "交互与提示") {
			t.Errorf("手势教程步骤 %q 仍残留旧路径“交互与提示”: %s", step, cp.proTip)
		}
	}

	a := newTestApp(t)
	a.Shell60 = true
	a.layout.DisabledModules = map[string]bool{
		"shelf":         true,
		"widgets":       true,
		"notifications": true,
		"plugins":       true,
		"focus":         true,
	}
	a.topSearchQuery20 = "暂存"
	tt := ui.NewTester(a.viewDynamic(func() {
		tok := theme60(&a.Palette)
		a.couiSearchResultsView20(&tok, 0, 0, 800)
	}), 820, 600)
	tt.Frame()
	if tt.HasText("暂存架与剪贴板") {
		t.Fatal("已停用 shelf 模块仍出现在全局搜索结果中")
	}

	a.topSearchQuery20 = "布局编辑器"
	a.requestRebuild()
	tt.Frame()
	if tt.HasText("播放进度样式") {
		t.Fatal("残留“布局编辑器”关键词仍可命中播放进度样式")
	}
}

// TestBatchENarrowWindowDialogsAndShelfToggle 验证窄/矮视口下弹窗可正常渲染不崩溃，
// 以及工作台窄窗下分区总开关自动折行保持可点击。
func TestBatchENarrowWindowDialogsAndShelfToggle(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Connected = true
	a.Page = PageShelf60
	a.shelfTab60 = 0
	// 窄宽度（w=520，segW=430 -> w-segW=90 < 240）触发分区总开关折行
	tt := ui.NewTester(a.viewDynamic(func() {
		a.shelfWorkbench60Page(16, 16, 520)
	}), 560, 720)
	tt.Frame()
	if _, ok := tt.AccessByRole(ui.RoleSwitch, "启用文件暂存架"); !ok {
		if _, ok2 := tt.Find("启用文件暂存架"); !ok2 {
			t.Fatal("窄窗下工作台分区总开关被隐藏，未自动折行渲染")
		}
	}

	// 验证矮/窄视口下应用提醒弹窗与手势教程弹窗可正常渲染且底部操作按钮可见
	a.showRuleDialog = true
	ttRule := ui.NewTester(a.viewDynamic(func() {
		a.ruleDialog(420, 360, "")
	}), 420, 360)
	ttRule.Frame()
	if _, ok := ttRule.AccessByRole(ui.RoleButton, "保存应用提醒"); !ok {
		t.Fatal("窄/矮视口下应用提醒弹窗保存按钮不可见")
	}
	a.showRuleDialog = false

	a.startGestureTutorial()
	ttTut := ui.NewTester(a.viewDynamic(func() {
		a.gestureTutorialView(420, 320)
	}), 420, 320)
	ttTut.Frame()
	if _, ok := ttTut.AccessByRole(ui.RoleButton, "跳过教程"); !ok {
		t.Fatal("窄/矮视口下手势教程弹窗跳过按钮不可见")
	}
}
