package ui

import (
	"fmt"
	"testing"
	"time"

	"dotisle/settings/mailbox"
	"github.com/egoist/mygo/ui"
)

// These views must work without a live core, account or update request.
func TestWorkspaces60Frames(t *testing.T) {
	RegisterFonts()
	for _, width := range []int{1220, 820} {
		for _, mode := range []string{"Light", "Dark"} {
			a := newTestApp(t)
			a.Shell60, a.Connected = true, true
			a.settings()["SettingsTheme"] = mode
			a.State["bundleVersion"] = "5.6.4"
			a.State["softwareUpdate"] = map[string]any{"phase": "idle"}
			a.Page, a.SettingsTab = PageSettings, 3
			tt := ui.NewTester(a.View, float32(width), 760)
			capture := func(name string, labels ...string) {
				t.Helper()
				a.Refresh()
				tt.Frame()
				tt.Advance(time.Second)
				tt.Frame()
				for _, label := range labels {
					if _, ok := tt.AccessNamed(label); !ok {
						t.Fatalf("%s at %d: missing %s", name, width, label)
					}
				}
				recordUIFixFrame(t, fmt.Sprintf("%s-%s-%d", name, mode, width), tt)
			}
			capture("about", "更新checkUpdate", "自动检查更新")
			a.navigate(PageFocus60)
			capture("focus", "添加新待办", "已完成", "流程")
			if err := tt.Click("计划"); err != nil {
				t.Fatal(err)
			}
			tt.Frame()
			if a.todoFilter60 != 1 {
				t.Fatal("plan tab did not switch")
			}
			a.navigate(PageMail60)
			capture("mail", "新邮件上岛", "验证码上岛", "登录 QQ 邮箱", "手动配置 IMAP")
			if err := tt.Click("新邮件上岛"); err != nil || !a.mailNotifyMuted.Load() {
				t.Fatalf("mail notification switch: %v", err)
			}
			account := &mailAccountState{
				account: mailbox.Account{Address: "studio@example.invalid", Server: "mail.example.invalid"},
				loaded:  true, unreadCount: 1, status: "本地示例",
				messages: []mailbox.Message{
					{UID: 1, Subject: "本周设计评审", From: "设计组", Date: time.Now(), Unread: true},
					{UID: 2, Subject: "下周迭代排期", From: "项目组", Date: time.Now(), Flagged: true},
				},
			}
			a.mail.accounts = []*mailAccountState{account}
			a.mail.activeID = account.account.ID()
			capture("inbox", "管理邮箱账户", "未读", "星标")
			if err := tt.Click("未读"); err != nil || a.mail.filterTab != 1 {
				t.Fatalf("unread tab: %v", err)
			}
		}
	}
}
