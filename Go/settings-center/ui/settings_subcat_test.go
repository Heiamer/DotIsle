package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

// TestSettingsSubcategoriesClickable 验证系统设置左侧一级分类与顶部二级菜单胶囊全部可正常点击切换（含坐标点击防遮挡验证）。
func TestSettingsSubcategoriesClickable(t *testing.T) {
	app := newTestApp(t)
	app.openSettings(128) // 灵动岛 -> 尺寸与排版
	tt := ui.NewTester(func() {
		app.View()
	}, 1180, 760)
	tt.Frame()

	clicks := []struct {
		label   string
		wantTab uint8
	}{
		{"设置分组 材质与取色", 129},
		{"设置分组 交互与提示", 130},
		{"设置分组 光效与动效", 131},
		{"设置分组 播放进度样式", tabIslandProgressStyles},
		{"设置分类 通知与提醒", 2},
		{"设置分组 设备连接", 5},
		{"设置分组 提醒音效", 6},
		{"设置分组 按应用提醒", 7},
		{"设置分类 音乐与歌词", 132},
		{"设置分组 歌词与本地文件", 1},
	}
	for _, tc := range clicks {
		if err := tt.Click(tc.label); err != nil {
			t.Fatalf("无法点击 %q: %v", tc.label, err)
		}
		tt.Frame()
		if app.SettingsTab != tc.wantTab {
			t.Fatalf("点击 %q 后 SettingsTab=%d, want %d", tc.label, app.SettingsTab, tc.wantTab)
		}
	}
}
