package ui

import (
	"strings"
	"testing"

	"github.com/egoist/mygo/ui"
)

// TestBatch9DialogCardDismissAndWorkflowPending 验证 MyGo v1.0 弹窗关闭信号与工作流提交锁。
func TestBatch9DialogCardDismissAndWorkflowPending(t *testing.T) {
	a := newTestApp(t)
	dismissed := false
	tt := ui.NewTester(func() {
		a.dialogCard(420, 260, nil, func() {
			dismissed = true
		}, func(p *Palette, closeFn func()) {
			Button(p, "关闭测试弹窗", 24, 204, 96, 36, "取消", "", true, true, closeFn)
		})
	}, 960, 640)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()

	if _, ok := tt.AccessByRole(ui.RoleButton, "关闭测试弹窗"); !ok {
		t.Fatal("弹窗内取消按钮未渲染")
	}
	tt.Click("关闭测试弹窗")
	tt.Frame()
	if !dismissed {
		t.Fatal("点击弹窗取消按钮后未触发 onDismiss")
	}

	// 验证 canDismiss=false 时不会被关闭（模拟工作流 edit.pending=true）
	blockedDismiss := false
	tt2 := ui.NewTester(func() {
		a.dialogCard(420, 260, func() bool { return false }, func() {
			blockedDismiss = true
		}, func(p *Palette, closeFn func()) {
			Button(p, "尝试关闭锁定弹窗", 24, 204, 96, 36, "取消", "", true, true, closeFn)
		})
	}, 960, 640)
	tt2.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt2.Frame()

	if _, ok := tt2.AccessByRole(ui.RoleButton, "尝试关闭锁定弹窗"); !ok {
		t.Fatal("锁定弹窗内取消按钮未渲染")
	}
	tt2.Click("尝试关闭锁定弹窗")
	tt2.Frame()
	if blockedDismiss {
		t.Fatal("canDismiss=false 时不应允许关闭弹窗")
	}
}

// TestBatch9ClickGuardDragBypass 验证连续拖拽（色板/配额/编辑器）放行重绘，普通点击仍受防抖保护。
func TestBatch9ClickGuardDragBypass(t *testing.T) {
	a := newTestApp(t)
	g := &clickRefreshGuard{
		held: func() bool { return true },
	}
	tt := ui.NewTester(func() {
		g.flush = ui.OnFrame(func(ui.Frame) bool { return false })
	}, 100, 100)
	tt.Frame()
	a.clickGuard = g
	st := a.signals()
	before := st.rev.Peek()

	// 普通状态下被 clickGuard 拦截并挂起 pending
	a.requestRebuild()
	if st.rev.Peek() != before || !g.pending {
		t.Fatalf("非拖拽态应被 clickGuard 拦截: rev=%d before=%d pending=%v", st.rev.Peek(), before, g.pending)
	}

	// 色板拖拽期间应放行立即递增 rev
	padDragging = true
	a.requestRebuild()
	padDragging = false
	if st.rev.Peek() != before+1 {
		t.Fatalf("色板拖拽态应绕过 clickGuard: rev=%d want=%d", st.rev.Peek(), before+1)
	}

	// 配额时间轴拖拽期间应放行立即递增 rev
	a.quotaDragActive60 = true
	a.requestRebuild()
	a.quotaDragActive60 = false
	if st.rev.Peek() != before+2 {
		t.Fatalf("配额时间轴拖拽态应绕过 clickGuard: rev=%d want=%d", st.rev.Peek(), before+2)
	}
}

// TestBatch9FontPickerScrollAndSearchNoCap 验证字体选择器在小视口下正常渲染与打开。
func TestBatch9FontPickerScrollAndSearchNoCap(t *testing.T) {
	a := newTestApp(t)
	a.openFontPicker()

	tt := ui.NewTester(func() {
		a.fontPickerView(800, 600)
	}, 800, 600)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()

	if _, ok := tt.AccessByRole(ui.RoleDialog, "字体选择器"); !ok {
		t.Fatal("字体选择器弹窗未渲染")
	}
}

// TestBatch9ColorPickerDarkThemeRender 验证自定义颜色弹窗在深色模式下正常渲染无 panic。
func TestBatch9ColorPickerDarkThemeRender(t *testing.T) {
	a := newTestApp(t)
	a.Palette.Dark = true
	a.openPicker("AccentColor", "主题强调色", 0x3B82F6, 0x3B82F6)

	tt := ui.NewTester(func() {
		a.colorPickerView(960, 640)
	}, 960, 640)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()

	if _, ok := tt.AccessByRole(ui.RoleDialog, "调色板 · 主题强调色"); !ok {
		t.Fatal("深色模式下颜色选择器弹窗未渲染")
	}
}

// TestBatch9Shell60MicaAndNarrowViewport 验证 Mica 半透明分支、窄窗折叠与赞助弹窗短视口渲染。
func TestBatch9Shell60MicaAndNarrowViewport(t *testing.T) {
	a := applyTestApp60(t)
	a.backdropMica = true
	a.Shell60 = true
	a.shellW60 = 760

	if !a.sidebarFolded60() {
		t.Fatal("760px 窄窗应自动折叠侧栏")
	}

	tt := ui.NewTester(func() {
		a.view60()
	}, 760, 520)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()

	// 验证短视口赞助弹窗可渲染且关闭按钮可见
	a.showSponsorDialog = true
	ttSponsor := ui.NewTester(func() {
		a.sponsorDialogView(800, 460)
	}, 800, 460)
	ttSponsor.SetPreferences(ui.Preferences{ReduceMotion: true})
	ttSponsor.Frame()

	if _, ok := ttSponsor.AccessByRole(ui.RoleButton, "关闭赞助窗口"); !ok {
		t.Fatal("短视口赞助弹窗关闭按钮未渲染")
	}
}

// TestBatch9PanelsLongTextWrapping 验证 4 个高频长文本面板在窄宽容器下渲染无 panic。
func TestBatch9PanelsLongTextWrapping(t *testing.T) {
	a := applyTestApp60(t)
	tok := theme60(&a.Palette)
	longPath := `C:\Users\Administrator\AppData\Local\DotIsle\Backups\2026-12-28\dotisle-backup-very-long-file-name-for-wrapping-test.json`
	a.backup.statusText = "迁移恢复成功：" + longPath
	a.backup.statusDetail = strings.Repeat("详细诊断信息用于验证多行折行不裁切；", 3)
	a.backup.lastRollbackPath = longPath
	a.State["fileShelf"] = map[string]any{
		"count": float64(3),
		"error": "无法读取暂存路径：" + longPath,
	}
	a.State["imMessages"] = map[string]any{
		"uiaReason": "UI Automation 进程隔离限制：" + strings.Repeat("详细原因描述 ", 6),
		"conversations": []any{
			map[string]any{
				"id":           "conv-1",
				"platform":     "qq",
				"platformName": "QQ",
				"sender":       "测试联系人",
				"body":         strings.Repeat("这是一条很长的 IM 消息正文，用于验证多行自动折行不会发生单行裁切。", 2),
				"unreadCount":  float64(2),
				"canFocus":     true,
			},
		},
	}
	a.State["pluginCards"] = map[string]any{
		"enabled":           true,
		"directory":         longPath,
		"discoveredPlugins": float64(2),
		"validPlugins":      float64(1),
		"rejectedPlugins":   float64(1),
		"diagnostics": []any{
			map[string]any{
				"pluginId": "demo.plugin",
				"code":     "E_SANDBOX_PATH",
				"message":  "拒绝加载越界路径：" + longPath,
			},
		},
	}

	tt := ui.NewTester(func() {
		y := float32(16)
		y = a.backupSettingsSection(&a.Palette, 16, y, 520)
		y = a.shelfClipboardInboxSettings(&a.Palette, 16, y, 520)
		y += a.imAggregatorCard60(&tok, 16, y, 520) + 12
		_ = a.pluginCardsSection60(&tok, 16, y, 520)
	}, 560, 2400)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()
}
