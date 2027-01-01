package ui

import (
	"context"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"dotisle/settings/mailbox"
	"dotisle/settings/prefs"

	"github.com/egoist/mygo/ui"
)

// ---------------------------------------------------------------------------
// 缺陷 1：邮箱发送或存草稿期间移除账户导致写信面板永久卡死（P1）

func TestRound2Defect1_RemoveAccountDuringSendAndIdleCompose(t *testing.T) {
	t.Run("sending_account_removed_unlocks_compose", func(t *testing.T) {
		a, first, _, settle := mailTester60(t, 1220, 760)
		a.Data = t.TempDir()
		ctx2, cancel2 := context.WithCancel(context.Background())
		t.Cleanup(cancel2)
		second := &mailAccountState{
			account: mailbox.Account{Address: "second@qq.com", Server: "imap.example.invalid", Secret: "y"},
			ctx:     ctx2, cancel: cancel2, refresh: make(chan struct{}, 1), loaded: true, status: "已连接", validity: 11,
		}
		a.mail.accounts = []*mailAccountState{first, second}
		if err := mailbox.SaveAccounts(a.Data, []mailbox.Account{first.account, second.account}); err != nil {
			t.Fatal(err)
		}

		a.mail.openComposeNew()
		a.mail.composeTo = "to@example.com"
		a.mail.composeBody = "测试正文"
		if a.mail.composeFrom != first.account.ID() {
			t.Fatalf("composeFrom = %q, want %q", a.mail.composeFrom, first.account.ID())
		}

		gate := make(chan struct{})
		a.finishCompose(first, func(ctx context.Context) (string, error) {
			<-gate
			return "", errors.New("cancelled")
		})
		if !a.mail.sending {
			t.Fatal("expected m.sending=true while finishCompose is in flight")
		}

		// 发送期间移除发件账户
		a.mail.confirming = true
		a.removeMail(first)
		if a.mail.sending {
			t.Fatal("removeMail must clear m.sending when removing composeFrom account")
		}
		if a.mail.composing || a.mail.composeFrom != "" {
			t.Fatalf("removeMail must reset compose context: composing=%v composeFrom=%q", a.mail.composing, a.mail.composeFrom)
		}

		// 放行后台协程完成回调，确认不会重新卡死或 panic
		close(gate)
		settle()
		if a.mail.sending {
			t.Fatal("m.sending must remain false after removed account async callback finishes")
		}
	})

	t.Run("finishCompose_callback_resets_sending_when_account_already_gone", func(t *testing.T) {
		a, first, _, settle := mailTester60(t, 1220, 760)
		a.mail.openComposeNew()
		a.mail.composeFrom = first.account.ID()

		gate := make(chan struct{})
		a.finishCompose(first, func(ctx context.Context) (string, error) {
			<-gate
			return "ok", nil
		})
		// 模拟账户列表在回调前已不包含 entry（未经过 removeMail 的竞态路径）
		a.mail.accounts = nil
		close(gate)
		settle()

		if a.mail.sending {
			t.Fatal("finishCompose async callback leaked m.sending=true when entry was removed")
		}
		if a.mail.composing || a.mail.composeFrom != "" {
			t.Fatalf("compose context not cleaned up on removed entry callback: composing=%v from=%q", a.mail.composing, a.mail.composeFrom)
		}
	})

	t.Run("idle_compose_account_removed_resets_context", func(t *testing.T) {
		a, first, _, _ := mailTester60(t, 1220, 760)
		a.Data = t.TempDir()
		if err := mailbox.SaveAccounts(a.Data, []mailbox.Account{first.account}); err != nil {
			t.Fatal(err)
		}
		a.mail.openComposeNew()
		a.mail.composeTo = "someone@example.com"
		a.mail.composeBody = "草稿内容"
		a.mail.confirming = true

		a.removeMail(first)
		if a.mail.composing || a.mail.sending || a.mail.composeFrom != "" {
			t.Fatalf("idle compose not reset after removing composeFrom account: composing=%v sending=%v from=%q",
				a.mail.composing, a.mail.sending, a.mail.composeFrom)
		}
		// 悬空调用 sendComposedMail 不应静默，应给出明确提示
		a.sendComposedMail()
		if !strings.Contains(a.toast, "发件账户") {
			t.Fatalf("expected missing sender toast, got %q", a.toast)
		}
	})
}

// ---------------------------------------------------------------------------
// 缺陷 2：屏幕小条窗口最大化变淡开关快照缺失致弹回与静默抹除（P1）

func TestRound2Defect2_PersistentAvoidMaximizedSurvivesFullCommit(t *testing.T) {
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	var lastVal map[string]any
	app.onCommand = func(name string, value any) {
		if name == "updatePersistent" {
			lastVal, _ = value.(map[string]any)
		}
	}

	// 模拟 C++ model.cpp 下发包含 avoid_maximized=true 的常驻配置快照
	app.State["persistent"] = map[string]any{
		"mode":                    "always_on",
		"layout_style":            "inline_strip",
		"strip_style":             "stacked",
		"strip_max_tiles":         float64(6),
		"strip_max_width":         float64(1080),
		"strip_compress_on_media": true,
		"avoid_maximized":         true,
		"idle_opacity":            float64(70),
		"reduced_motion":          false,
	}

	snap := app.persistentConfigSnapshot()
	if !persistentBool(snap, "avoid_maximized", false) {
		t.Fatalf("persistentConfigSnapshot dropped avoid_maximized=true: %#v", snap["avoid_maximized"])
	}

	// 修改同卡片的另一项开关并整包提交，avoid_maximized 必须保持 true
	snap["reduced_motion"] = true
	app.commitPersistentConfig(snap)
	pObj, _ := lastVal["persistent"].(map[string]any)
	if !persistentBool(pObj, "avoid_maximized", false) {
		t.Fatalf("commitPersistentConfig overwrote avoid_maximized: got %#v, want true", pObj["avoid_maximized"])
	}
	if !persistentBool(pObj, "reduced_motion", false) {
		t.Fatalf("commitPersistentConfig did not persist reduced_motion=true: %#v", pObj["reduced_motion"])
	}
}

// ---------------------------------------------------------------------------
// 缺陷 3：智能邮箱新邮件上岛开关仅存内存导致重启后静默重置（P1）

func TestRound2Defect3_MailNotifyMutedPersistsAcrossRestart(t *testing.T) {
	dataDir := t.TempDir()
	prefsPath, _, _ := prefs.Paths(dataDir)

	a := newTestApp(t)
	a.Data = dataDir
	a.Prefs = prefs.Default()
	a.LoadStartupSettings()
	if a.mailNotifyMuted.Load() {
		t.Fatal("default mailNotifyMuted should be false (enabled)")
	}

	// 关闭「新邮件上岛」并持久化到 preferences.json
	a.setMailNotifyMuted(true)
	if !a.mailNotifyMuted.Load() || !a.Prefs.MailNotifyMuted {
		t.Fatal("setMailNotifyMuted(true) did not update state")
	}

	// 模拟重启控制中心：全新 App 从磁盘重新加载偏好
	loaded, _, err := prefs.LoadWithRecovery(prefsPath)
	if err != nil {
		t.Fatalf("LoadWithRecovery: %v", err)
	}
	restarted := newTestApp(t)
	restarted.Data = dataDir
	restarted.Prefs = loaded
	restarted.LoadStartupSettings()
	if !restarted.Prefs.MailNotifyMuted || !restarted.mailNotifyMuted.Load() {
		t.Fatalf("restarted app lost mailNotifyMuted=true: prefs=%v atomic=%v",
			restarted.Prefs.MailNotifyMuted, restarted.mailNotifyMuted.Load())
	}

	// 再次开启并模拟二次重启
	restarted.setMailNotifyMuted(false)
	loaded2, _, err := prefs.LoadWithRecovery(prefsPath)
	if err != nil {
		t.Fatalf("LoadWithRecovery 2: %v", err)
	}
	restarted2 := newTestApp(t)
	restarted2.Data = dataDir
	restarted2.Prefs = loaded2
	restarted2.LoadStartupSettings()
	if restarted2.Prefs.MailNotifyMuted || restarted2.mailNotifyMuted.Load() {
		t.Fatalf("restarted2 app lost mailNotifyMuted=false: prefs=%v atomic=%v",
			restarted2.Prefs.MailNotifyMuted, restarted2.mailNotifyMuted.Load())
	}
}

// ---------------------------------------------------------------------------
// 缺陷 4：邮箱阅读器按每封邮件 UID 注册滚动状态致常驻无界泄漏（P1）

func TestRound2Defect4_MailReaderScrollKeyBoundedAndResetsOnSwitch(t *testing.T) {
	a, entry, tt, _ := mailTester60(t, 1220, 760)
	longBody := strings.Repeat("这是一段用于测试滚动复位的邮件正文内容。\n", 80)

	// 连续打开 100 封不同 UID 邮件
	for uid := uint32(1000); uid < 1100; uid++ {
		preview, err := mailbox.SealPreview(longBody)
		if err != nil {
			t.Fatal(err)
		}
		a.mail.read = &mailRead{
			account:  entry,
			message:  mailbox.Message{UID: uid, Subject: fmt.Sprintf("邮件 #%d", uid), From: "发件人 <a@example.com>", Date: time.Now()},
			validity: entry.validity,
			preview:  preview,
			loaded:   true,
		}
		a.Refresh()
		tt.Frame()

		// 切到新邮件时滚动位置必须已复位到 0
		sc := a.namedScroll(mailLetterScrollKey)
		if sc.Y() != 0 {
			t.Fatalf("uid %d did not reset scroll Y to 0: got %v", uid, sc.Y())
		}
		// 模拟用户向下滚动，验证下一封邮件打开时能自动归零
		sc.ScrollTo(0, 180)
	}

	// 检查 scrolls 映射中 mail-letter* 键数量严格等于 1（无界泄漏已消除）
	st := a.signals()
	letterKeys := 0
	for k := range st.scrolls {
		if strings.HasPrefix(k, "mail-letter") {
			letterKeys++
		}
	}
	if letterKeys != 1 {
		t.Fatalf("mail-letter scroll keys leaked: got %d keys, want 1 (all keys: %v)", letterKeys, len(st.scrolls))
	}
	if _, ok := st.scrolls[mailLetterScrollKey]; !ok {
		t.Fatalf("expected constant scroll key %q in scrolls map", mailLetterScrollKey)
	}
}

// ---------------------------------------------------------------------------
// 缺陷 5：草稿箱继续编辑异步竞态永久删原草稿且静默丢弃附件（P1）

func TestRound2Defect5_DraftEditBlockedWhileLoadingAndProtectsAttachments(t *testing.T) {
	t.Run("loading_draft_disables_and_blocks_edit", func(t *testing.T) {
		a, entry, tt, _ := mailTester60(t, 1220, 760)
		entry.folders = append(entry.folders, mailbox.Folder{Name: "Drafts", Role: mailbox.RoleDrafts})
		entry.folder = "Drafts"
		draftMsg := mailbox.Message{UID: 501, Subject: "未完成草稿", To: "bob@example.com", Date: time.Now()}
		entry.messages = []mailbox.Message{draftMsg}
		a.mail.read = &mailRead{
			account:  entry,
			message:  draftMsg,
			validity: entry.validity,
			status:   "正在加载邮件…",
			loaded:   false,
		}
		a.Refresh()
		tt.Frame()

		if !tt.HasText("加载中…") {
			t.Fatalf("expected loading state on draft edit button, texts=%v", tt.Texts())
		}
		// 即使直接触发 editDraft，也必须拦截且严禁绑定 composeDraft
		a.editDraft(a.mail.read)
		if a.mail.composing || a.mail.composeDraft.uid != 0 {
			t.Fatalf("loading draft must not enter compose or bind composeDraft: composing=%v draft=%+v",
				a.mail.composing, a.mail.composeDraft)
		}
	})

	t.Run("draft_with_attachments_fetch_failure_never_binds_purge_ref", func(t *testing.T) {
		a, entry, _, settle := mailTester60(t, 1220, 760)
		ctx, cancel := context.WithCancel(context.Background())
		t.Cleanup(cancel)
		entry.ctx = ctx
		entry.folders = append(entry.folders, mailbox.Folder{Name: "Drafts", Role: mailbox.RoleDrafts})
		entry.folder = "Drafts"
		draftMsg := mailbox.Message{UID: 502, Subject: "带附件草稿", To: "bob@example.com", Date: time.Now()}
		preview, err := mailbox.SealPreview("正文内容")
		if err != nil {
			t.Fatal(err)
		}
		a.mail.read = &mailRead{
			account:     entry,
			message:     draftMsg,
			validity:    entry.validity,
			preview:     preview,
			loaded:      true,
			attachments: []mailbox.Attachment{{Name: "report.pdf", Size: 1024, Part: []int{2}}},
		}

		origFetch := mailSaveAttachmentFunc
		t.Cleanup(func() { mailSaveAttachmentFunc = origFetch })
		mailSaveAttachmentFunc = func(ctx context.Context, account mailbox.Account, folder string, validity, uid uint32, file mailbox.Attachment, w io.Writer) error {
			return errors.New("imap timeout")
		}

		a.editDraft(a.mail.read)
		settle()

		if !a.mail.composing {
			t.Fatal("expected compose editor to open with text body")
		}
		if a.mail.composeDraft.uid != 0 {
			t.Fatalf("composeDraft must stay zero when attachment staging fails to prevent Purge: %+v", a.mail.composeDraft)
		}
		if !strings.Contains(a.toast, "保留服务器原草稿") {
			t.Fatalf("expected warning toast about preserving server draft, got %q", a.toast)
		}
	})

	t.Run("draft_with_attachments_staged_and_cleaned_up", func(t *testing.T) {
		a, entry, _, settle := mailTester60(t, 1220, 760)
		ctx, cancel := context.WithCancel(context.Background())
		t.Cleanup(cancel)
		entry.ctx = ctx
		entry.folders = append(entry.folders, mailbox.Folder{Name: "Drafts", Role: mailbox.RoleDrafts})
		entry.folder = "Drafts"
		draftMsg := mailbox.Message{UID: 503, Subject: "完整附件草稿", To: "bob@example.com", Date: time.Now()}
		preview, err := mailbox.SealPreview("含附件正文")
		if err != nil {
			t.Fatal(err)
		}
		a.mail.read = &mailRead{
			account:  entry,
			message:  draftMsg,
			validity: entry.validity,
			preview:  preview,
			loaded:   true,
			attachments: []mailbox.Attachment{
				{Name: "doc.txt", Size: 5, Part: []int{2}},
				{Name: "doc.txt", Size: 5, Part: []int{3}},
			},
		}

		origFetch := mailSaveAttachmentFunc
		t.Cleanup(func() { mailSaveAttachmentFunc = origFetch })
		mailSaveAttachmentFunc = func(ctx context.Context, account mailbox.Account, folder string, validity, uid uint32, file mailbox.Attachment, w io.Writer) error {
			_, err := w.Write([]byte("hello"))
			return err
		}

		a.editDraft(a.mail.read)
		settle()

		if len(a.mail.composeFiles) != 2 {
			t.Fatalf("staged composeFiles = %v, want 2", a.mail.composeFiles)
		}
		if a.mail.composeDraft.uid != draftMsg.UID {
			t.Fatalf("composeDraft.uid = %d, want %d after all attachments staged", a.mail.composeDraft.uid, draftMsg.UID)
		}
		tempDir := a.mail.composeTempDir
		if tempDir == "" {
			t.Fatal("expected composeTempDir to be tracked")
		}
		for _, p := range a.mail.composeFiles {
			if _, statErr := os.Stat(p); statErr != nil {
				t.Fatalf("staged attachment missing on disk (%s): %v", p, statErr)
			}
		}
		a.mail.closeCompose()
		if _, statErr := os.Stat(tempDir); !os.IsNotExist(statErr) {
			t.Fatalf("closeCompose did not clean up composeTempDir %s", tempDir)
		}
	})
}

// ---------------------------------------------------------------------------
// 缺陷 6：通用设置提醒音效四类手风琴点击无响应致音效配置锁死（P1）

func TestRound2Defect6_SoundAccordionsToggleAndRebuild(t *testing.T) {
	RegisterFonts()
	origOpen := leafSoundOpen
	t.Cleanup(func() { leafSoundOpen = origOpen })
	leafSoundOpen = [4]bool{}

	a := newTestApp(t)
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	tt := ui.NewTester(a.viewDynamic(func() {
		a.soundsBody(&a.Palette, 0, 0, 760)
	}), 800, 1400)
	tt.Frame()

	titles := []string{"应用通知", "待办提醒", "设备连接", "计时器"}
	for idx, title := range titles {
		beforeRev := a.signals().rev.Peek()
		if err := tt.Click("切换" + title); err != nil {
			t.Fatalf("click accordion %s open: %v", title, err)
		}
		tt.Frame()
		if !leafSoundOpen[idx] {
			t.Fatalf("accordion %s did not open", title)
		}
		if a.signals().rev.Peek() <= beforeRev {
			t.Fatalf("accordion %s open did not trigger rebuild signal", title)
		}

		// 再次点击收起
		beforeCloseRev := a.signals().rev.Peek()
		if err := tt.Click("切换" + title); err != nil {
			t.Fatalf("click accordion %s close: %v", title, err)
		}
		tt.Frame()
		if leafSoundOpen[idx] {
			t.Fatalf("accordion %s did not close", title)
		}
		if a.signals().rev.Peek() <= beforeCloseRev {
			t.Fatalf("accordion %s close did not trigger rebuild signal", title)
		}
	}
}

// ---------------------------------------------------------------------------
// 缺陷 7：顶部全局搜索框临时信号整树重建导致连续打字失焦（P1）

func TestRound2Defect7_SearchBoxesReusePersistentSignals(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)

	// 1. 顶部全局搜索框 headerSearch60
	ttTop := ui.NewTester(a.viewDynamic(func() {
		tk := theme60(&a.Palette)
		a.headerSearch60(&tk, 10, 10, 220, 32, a.topSearchQuery20 != "")
	}), 300, 80)
	ttTop.Frame()

	sig1 := a.namedStringSignal("top-search-20", a.topSearchQuery20)
	a.topSearchQuery20 = "灵动岛"
	a.requestRebuild()
	ttTop.Frame()
	sig2 := a.namedStringSignal("top-search-20", a.topSearchQuery20)
	if sig1 != sig2 {
		t.Fatal("headerSearch60 replaced signal instance across rebuilds")
	}
	if sig2.Peek() != "灵动岛" {
		t.Fatalf("headerSearch60 signal value = %q, want 灵动岛", sig2.Peek())
	}
	// 外部清空搜索词时信号值同步清空
	a.topSearchQuery20 = ""
	a.requestRebuild()
	ttTop.Frame()
	if sig2.Peek() != "" {
		t.Fatalf("headerSearch60 signal did not sync on external clear: got %q", sig2.Peek())
	}

	// 2. 同源设置侧栏搜索框 settingsSidebar20
	ttSettings := ui.NewTester(a.viewDynamic(func() {
		tk := theme60(&a.Palette)
		a.settingsSidebar20(&tk, 0, 0, 240, 520, 0)
	}), 260, 540)
	ttSettings.Frame()

	ss1 := a.namedStringSignal("settings-panel-search", a.settingsPanel.query)
	a.settingsPanel.query = "提醒音效"
	a.requestRebuild()
	ttSettings.Frame()
	ss2 := a.namedStringSignal("settings-panel-search", a.settingsPanel.query)
	if ss1 != ss2 {
		t.Fatal("settingsSidebar20 replaced signal instance across rebuilds")
	}
	if ss2.Peek() != "提醒音效" {
		t.Fatalf("settingsSidebar20 signal value = %q, want 提醒音效", ss2.Peek())
	}
	a.settingsPanel.query = ""
	a.requestRebuild()
	ttSettings.Frame()
	if ss2.Peek() != "" {
		t.Fatalf("settingsSidebar20 signal did not sync on external clear: got %q", ss2.Peek())
	}
}

// ---------------------------------------------------------------------------
// 缺陷 8：三栏邮箱账户管理切号误弹旧版单栏收件箱遮盖工作台（P1）

func TestRound2Defect8_MailAccountSwitchOnPageMail60ClosesModal(t *testing.T) {
	a, first, tt, _ := mailTester60(t, 1220, 760)
	ctx2, cancel2 := context.WithCancel(context.Background())
	t.Cleanup(cancel2)
	second := &mailAccountState{
		account: mailbox.Account{Address: "second-work@qq.com", Server: "imap.example.invalid", Secret: "y"},
		ctx:     ctx2, cancel: cancel2, refresh: make(chan struct{}, 1), loaded: true, status: "已连接", validity: 22,
		folders:  []mailbox.Folder{{Name: "INBOX", Role: mailbox.RoleInbox}},
		messages: []mailbox.Message{{UID: 201, Subject: "第二个账户的收件箱邮件", From: "系统 <sys@example.com>", Date: time.Now()}},
	}
	a.mail.accounts = []*mailAccountState{first, second}
	a.mail.activeID = first.account.ID()

	// 在三栏邮箱页打开「账户与提醒」弹窗
	a.mail.managing = true
	a.mailOpen = true
	a.Refresh()
	tt.Frame()
	tt.Frame()

	mailClick(t, tt, "切换至 "+second.account.Address)

	if a.mail.active() != second {
		t.Fatalf("active account = %v, want %v", a.mail.active(), second)
	}
	if a.mailOpen {
		t.Fatal("a.mailOpen stayed true after switching account on PageMail60 (would show legacy single-column mailInbox)")
	}
	if a.mail.managing {
		t.Fatal("m.managing should be false after switching account")
	}
	// 旧版单栏收件箱的专属按钮「刷新收件箱」绝不应出现
	if _, ok := tt.Find("刷新收件箱"); ok {
		t.Fatal("legacy single-column mailInbox modal was rendered on top of PageMail60")
	}
}

// ---------------------------------------------------------------------------
// 缺陷 9：三栏邮箱写信面板多附件无滚动致正文穿透覆盖发送栏（P2）

func TestRound2Defect9_ComposeMultiAttachmentsNoOverlap(t *testing.T) {
	// 1. 纯几何不变式验证：展开抄送/密送（y=220）+ 15~20 个附件在不同窗口高度下严格无重叠、无越界
	heights := []float32{760, 620, 500, 420}
	counts := []int{0, 1, 5, 15, 20}
	const expandedFieldsBottom float32 = mailToolbarH60 + 4*42 // 52 + 168 = 220

	for _, h := range heights {
		for _, n := range counts {
			attachTop, attachH, bodyTop, bodyH, footTop := mailComposeLayout60(expandedFieldsBottom, h, n)
			if attachTop != expandedFieldsBottom {
				t.Fatalf("h=%v n=%d: attachTop=%v, want %v", h, n, attachTop, expandedFieldsBottom)
			}
			if attachH > mailComposeAttachMaxH60 {
				t.Fatalf("h=%v n=%d: attachH=%v exceeds max %v", h, n, attachH, mailComposeAttachMaxH60)
			}
			if attachTop+attachH > bodyTop {
				t.Fatalf("h=%v n=%d: attachments [%v,%v] overlap bodyTop=%v", h, n, attachTop, attachTop+attachH, bodyTop)
			}
			if bodyTop+bodyH > footTop {
				t.Fatalf("h=%v n=%d: body [%v,%v] overlaps footer footTop=%v", h, n, bodyTop, bodyTop+bodyH, footTop)
			}
			if bodyH <= 0 {
				t.Fatalf("h=%v n=%d: bodyH=%v must remain positive", h, n, bodyH)
			}
		}
	}

	// 2. 真实渲染验证：在 1220×760 窗口下展开抄送/密送并挂载 20 个附件，确认滚动容器键唯一且正常渲染
	a, _, tt, _ := mailTester60(t, 1220, 760)
	a.mail.openComposeNew()
	a.mail.composeMore = true
	files := make([]string, 20)
	for i := range files {
		files[i] = filepath.Join("C:\\tmp", fmt.Sprintf("attachment-%02d.pdf", i+1))
	}
	a.mail.composeFiles = files
	a.Refresh()
	tt.Frame()
	tt.Frame()

	if _, ok := a.signals().scrolls[mailComposeAttachScrollKey]; !ok {
		t.Fatalf("expected compose attachment scroll container key %q to be registered", mailComposeAttachScrollKey)
	}
	if !tt.HasText("发送") || !tt.HasText("附件") || !tt.HasText("丢弃") {
		t.Fatalf("footer action buttons missing under 20 attachments: %v", tt.Texts())
	}
}
