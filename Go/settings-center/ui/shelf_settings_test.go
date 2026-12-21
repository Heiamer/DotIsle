package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestShelfClipboardInboxCOUI17RenderAndCommands(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Connected = true
	a.State["fileShelf"] = map[string]any{"count": float64(2)}
	a.State["clipboardHistory"] = map[string]any{"count": float64(3), "privacySkipped": float64(1)}
	a.State["notificationInbox"] = map[string]any{"count": float64(4), "unreadCount": float64(2)}

	var cmds []string
	a.onCommand = func(name string, _ any) {
		cmds = append(cmds, name)
	}

	tt := ui.NewTester(func(c *ui.Context) {
		a.shelfClipboardInboxSettings(c, &a.Palette, 20, 20, 760)
	}, 960, 1100)
	tt.Frame()

	for _, want := range []string{
		"文件暂存架（拖拽中转）",
		"剪贴板历史（隐私优先 · 默认关闭）",
		"通知收件箱",
		"跳过密码管理器与验证码内容",
	} {
		if !tt.HasText(want) {
			t.Fatalf("shelfClipboardInboxSettings missing expected text %q; got %v", want, tt.Texts())
		}
	}

	for _, label := range []string{
		"清空文件暂存架",
		"清空非置顶剪贴板历史",
		"收件箱全部已读",
		"刷新通知收件箱",
		"清空通知收件箱",
	} {
		if err := tt.Click(label); err != nil {
			t.Fatalf("failed to click %q: %v", label, err)
		}
	}

	wantCmds := []string{"shelfClear", "clipboardClear", "inboxMarkAllRead", "inboxRefresh", "inboxClear"}
	if len(cmds) != len(wantCmds) {
		t.Fatalf("command count mismatch: got %v, want %v", cmds, wantCmds)
	}
	for i, w := range wantCmds {
		if cmds[i] != w {
			t.Fatalf("cmd[%d] = %q, want %q", i, cmds[i], w)
		}
	}

	// 验证 applyCommandReply 实时回写快照与读取 error 字段
	a.applyCommandReply("shelfClear", map[string]any{
		"success":   true,
		"message":   "已清空文件暂存架",
		"fileShelf": map[string]any{"count": float64(0)},
	}, nil)
	if mapIntField(a.shelfSnapshotMap(), "count") != 0 {
		t.Fatalf("expected fileShelf count updated to 0, got %+v", a.shelfSnapshotMap())
	}
}
