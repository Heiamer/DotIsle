package ui

import (
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"

	"dotisle/settings/mailbox"
	"dotisle/settings/prefs"
	"github.com/egoist/mygo/ui"
)

// TestIssue1MusicLyricGlowRemovedFromSearchAndPage 验证问题 1：
// 歌词柔光死开关已从设置搜索标签和设置中心 UI 中移除，不再误导用户。
func TestIssue1MusicLyricGlowRemovedFromSearchAndPage(t *testing.T) {
	for _, cat := range settingsCategories {
		for _, entry := range cat.sections {
			if strings.Contains(entry.tags, "歌词柔光") {
				t.Fatalf("settingsCategories 仍包含已移除的歌词柔光标签: tab=%d tags=%q", entry.tab, entry.tags)
			}
		}
	}
	a, tt := navigationTester60(t)
	a.openUnifiedIslandSetting(1)
	tt.Frame()
	if tt.HasText("歌词柔光") {
		t.Fatal("歌词与外观页不应再渲染已移除的「歌词柔光」无效开关")
	}
}

// TestIssue2MusicPreviewAppearanceReadsIslandFontFamily 验证问题 2：
// musicPreviewAppearance 必须读取 IslandFontFamily（而不是拼错的 IslandFontFamilyRender）。
func TestIssue2MusicPreviewAppearanceReadsIslandFontFamily(t *testing.T) {
	a := newTestApp(t)
	a.State["settings"] = map[string]any{
		"IslandFontFamily":       "Cascadia Mono",
		"IslandFontFamilyRender": "WrongFont",
	}
	appearance := a.musicPreviewAppearance()
	if !slices.Contains(appearance, any("Cascadia Mono")) {
		t.Fatalf("musicPreviewAppearance 未包含 IslandFontFamily 的值: %v", appearance)
	}
	if slices.Contains(appearance, any("WrongFont")) {
		t.Fatalf("musicPreviewAppearance 不应再读取错误键 IslandFontFamilyRender: %v", appearance)
	}
}

// TestIssue3NoLyricDisplayBatchedSinglePush 验证问题 3：
// 切换任务栏无歌词时展示模式必须合并为 1 次 IPC 写入，并同步更新本地乐观状态，
// 防止 3 次串行 push 导致后写覆盖前写。
func TestIssue3NoLyricDisplayBatchedSinglePush(t *testing.T) {
	a := newTestApp(t)
	a.State["settings"] = map[string]any{
		"taskbar": map[string]any{
			"noLyricDisplay": map[string]any{
				"searching":    "songInfo",
				"instrumental": "songInfo",
				"notFound":     "songInfo",
			},
		},
	}

	a.Connected = true
	var pushed []map[string]any
	a.onCommand = func(cmd string, value any) {
		if cmd != "update" {
			return
		}
		payload, _ := value.(map[string]any)
		if payload["key"] == "taskbar" {
			if m, ok := payload["value"].(map[string]any); ok {
				pushed = append(pushed, m)
			}
		}
	}

	a.pushNoLyricFields(map[string]string{
		"searching":    "hint",
		"instrumental": "hint",
		"notFound":     "hint",
	})

	if len(pushed) != 1 {
		t.Fatalf("批量切换 noLyricDisplay 应只触发 1 次 IPC 推送，实际 %d 次: %v", len(pushed), pushed)
	}
	nl, ok := pushed[0]["noLyricDisplay"].(map[string]any)
	if !ok {
		t.Fatalf("推送载荷缺少 noLyricDisplay 字段: %v", pushed[0])
	}
	for _, field := range []string{"searching", "instrumental", "notFound"} {
		if nl[field] != "hint" {
			t.Fatalf("推送载荷 %s=%v，期望 hint", field, nl[field])
		}
		if got := a.noLyricPolicy(field, ""); got != "hint" {
			t.Fatalf("本地乐观快照 %s=%q，期望 hint", field, got)
		}
	}
}

// TestIssue4DisabledModulesClearAndStateCReadOnlyGuard 验证问题 4：
// 1. 通过 pushNative/applyIsland60 重新开启原生模块时自动清除 DisabledModules[id]；
// 2. State C（PrefsReadOnly / 损坏文件）下 saveCenterLayout60 拒绝落盘覆盖损坏文件。
func TestIssue4DisabledModulesClearAndStateCReadOnlyGuard(t *testing.T) {
	a := newTestApp(t)
	a.layout.DisabledModules = map[string]bool{
		"notifications": true,
		"media":         true,
	}

	a.pushNative("NotificationsEnabled", true)
	if a.layout.DisabledModules["notifications"] {
		t.Fatal("重新开启通知后必须清除 notifications 禁用标记")
	}
	if !a.layout.DisabledModules["media"] {
		t.Fatal("不应清除未操作的媒体禁用标记")
	}

	a.pushNative("MediaEnabled", true)
	if a.layout.DisabledModules["media"] {
		t.Fatal("重新开启媒体后必须清除 media 禁用标记")
	}

	a.layout.DisabledModules["bluetooth"] = true
	a.ensureIslandDraft60()
	a.islandDraft.modules["devices"] = true
	a.applyIsland60("DeviceRemindersEnabled")
	if a.layout.DisabledModules["bluetooth"] {
		t.Fatal("重新开启设备提醒后必须清除 bluetooth 禁用标记")
	}

	// State C: PrefsReadOnly 时拒绝覆盖损坏的 center-layout.json
	dir := t.TempDir()
	layoutFile := filepath.Join(dir, "center-layout.json")
	corruptPayload := []byte("{corrupt-center-layout")
	if err := os.WriteFile(layoutFile, corruptPayload, 0o600); err != nil {
		t.Fatal(err)
	}
	a.Data = dir
	a.PrefsReadOnly = true
	a.saveCenterLayout60()

	after, err := os.ReadFile(layoutFile)
	if err != nil {
		t.Fatal(err)
	}
	if string(after) != string(corruptPayload) {
		t.Fatalf("State C 只读模式下不应覆盖损坏的 center-layout.json，实际写入了 %q", string(after))
	}
}

// TestIssue7IslandModuleDragStartYAndPacketGuard 验证问题 7：
// 拖拽灵动岛模块期间应记录真实 startY、抑制后台状态包打断重建。
func TestIssue7IslandModuleDragStartYAndPacketGuard(t *testing.T) {
	a := newTestApp(t)
	a.Page = PageIsland60
	a.islandModuleDrag60 = islandModuleDrag60{
		key:    "WeatherEnabled",
		startY: 180,
		target: 1,
	}

	if a.shouldRefreshForPacket(map[string]any{"settings": map[string]any{}}, true, "") {
		t.Fatal("灵动岛模块拖拽期间 shouldRefreshForPacket 必须返回 false，防止重建清空手势捕获")
	}

	a.islandModuleDrag60 = islandModuleDrag60{}
	if !a.shouldRefreshForPacket(map[string]any{"settings": map[string]any{}}, true, "") {
		t.Fatal("拖拽结束后应恢复正常刷新")
	}
}

// TestIssue8SearchRoutingForFontAndCompactSize 验证问题 8：
// 搜索「字体」和「紧凑尺寸」应命中外观排版页签（tab 128），不再误跳到通用/备份页（tab 4）。
func TestIssue8SearchRoutingForFontAndCompactSize(t *testing.T) {
	var tab4Tags, tab128Tags string
	for _, cat := range settingsCategories {
		for _, entry := range cat.sections {
			if entry.tab == 4 {
				tab4Tags = entry.tags
			}
			if entry.tab == 128 {
				tab128Tags = entry.tags
			}
		}
	}
	for _, kw := range []string{"字体", "紧凑", "尺寸"} {
		if strings.Contains(tab4Tags, kw) {
			t.Fatalf("tab 4 不应再包含 %q 关键词: %q", kw, tab4Tags)
		}
		if !strings.Contains(tab128Tags, kw) {
			t.Fatalf("tab 128 必须包含 %q 关键词以便正确路由: %q", kw, tab128Tags)
		}
	}

	a, tt := navigationTester60(t)
	if err := tt.Click("搜索功能与设置"); err != nil {
		t.Fatal(err)
	}
	tt.Type("字体")
	tt.Frame()
	if !tt.HasText("灵动岛材质、光效与排版") {
		t.Fatal("搜索「字体」未命中「灵动岛材质、光效与排版」")
	}
	if err := tt.Click("灵动岛材质、光效与排版"); err != nil {
		t.Fatalf("点击字体搜索结果失败: %v", err)
	}
	tt.Frame()
	if a.Page != PageIsland60 {
		t.Fatalf("点击字体搜索项后应进入灵动岛页，实际 page=%d", a.Page)
	}
	if a.islandBaseTab != 3 || a.islandAdvSubTab != 0 {
		t.Fatalf("字体搜索未路由至尺寸与排版：%d/%d", a.islandBaseTab, a.islandAdvSubTab)
	}

	if err := tt.Click("搜索功能与设置"); err != nil {
		t.Fatal(err)
	}
	tt.Type("紧凑尺寸")
	tt.Frame()
	if !tt.HasText("灵动岛材质、光效与排版") {
		t.Fatal("搜索「紧凑尺寸」未命中「灵动岛材质、光效与排版」")
	}
}

// TestIssue12MailNarrowBulkBarVisibleWhenPicked 验证问题 12：
// 窄窗口模式下勾选多封邮件后，必须展示批量操作栏（已读、星标、移动、删除、取消）。
func TestIssue12MailNarrowBulkBarVisibleWhenPicked(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.Connected = true
	a.Page = PageMail60
	a.State["settings"] = map[string]any{"MailExtensionEnabled": true}
	a.layout.DisabledModules = map[string]bool{"mail": false}
	if err := prefs.SaveCenterLayout(filepath.Join(a.Data, "center-layout.json"), a.layout); err != nil {
		t.Fatal(err)
	}
	a.mail.accounts = []*mailAccountState{
		{
			account: mailbox.Account{Address: "user@example.com"},
			folders: []mailbox.Folder{{Name: "INBOX", Role: mailbox.RoleInbox}, {Name: "Trash", Role: mailbox.RoleTrash}, {Name: "Archive", Role: mailbox.RoleArchive}},
			messages: []mailbox.Message{
				{UID: 10, Subject: "第一封邮件", From: "Alice", Unread: true},
				{UID: 11, Subject: "第二封邮件", From: "Bob", Unread: false},
			},
		},
	}
	a.mail.activeID = "user@example.com"
	a.mail.picked = map[uint32]bool{10: true, 11: true}

	// 窄窗宽度 760（< 980，narrow == true）
	tt := ui.NewTester(a.View, 760, 640)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true, TextScale: 1})
	tt.Frame()

	if !tt.HasText("已选 2 封") {
		t.Fatal("窄窗口多选邮件后未展示「已选 2 封」批量操作栏")
	}
	for _, label := range []string{"标为已读", "加星标", "移动到", "归档", "删除", "取消"} {
		if _, ok := tt.Find(label); !ok {
			t.Fatalf("窄窗口批量操作栏缺少按钮: %s", label)
		}
	}
}

// TestIssue13FontPickerSearchScrollAndConfirm 验证问题 13：
// 字体选择器支持搜索过滤、滚动容器与选择确认并推送 IslandFontFamily。
func TestIssue13FontPickerSearchScrollAndConfirm(t *testing.T) {
	systemFamiliesCache = []string{"Arial", "Cascadia Mono", "Consolas", "Segoe UI"}
	defer func() { systemFamiliesCache = nil }()

	a, tt := navigationTester60(t)
	a.Connected = true
	var pushedKey string
	var pushedVal any
	a.onCommand = func(cmd string, value any) {
		if cmd != "update" {
			return
		}
		payload, _ := value.(map[string]any)
		pushedKey, _ = payload["key"].(string)
		pushedVal = payload["value"]
	}

	a.openFontPicker()
	if a.fontPicker == nil || a.fontPicker.querySig == nil || a.fontPicker.scroll == nil {
		t.Fatal("openFontPicker 未正确初始化持久化 querySig 与 scroll 状态")
	}
	tt.Frame()

	if !tt.HasText("选择字体 · 灵动岛") {
		t.Fatal("字体选择器弹窗未渲染")
	}
	if err := tt.Click("搜索字体名称"); err != nil {
		t.Fatal(err)
	}
	tt.Type("Cascadia")
	tt.Frame()

	if !tt.HasText("Cascadia Mono") {
		t.Fatal("搜索 Cascadia 后未显示匹配字体 Cascadia Mono")
	}
	if err := tt.Click("Cascadia Mono"); err != nil {
		t.Fatalf("点击字体行失败: %v", err)
	}
	tt.Frame()
	if a.fontPicker.selected != "Cascadia Mono" {
		t.Fatalf("点击字体行后 selected=%q，期望 Cascadia Mono", a.fontPicker.selected)
	}

	if err := tt.Click("确认更换"); err != nil {
		t.Fatalf("点击确定按钮失败: %v", err)
	}
	tt.Frame()

	if a.fontPicker != nil {
		t.Fatal("点击确定后字体选择器弹窗应关闭")
	}
	if pushedKey != "IslandFontFamily" || pushedVal != "Cascadia Mono" {
		t.Fatalf("确定字体后应推送 IslandFontFamily=Cascadia Mono，实际 %s=%v", pushedKey, pushedVal)
	}
}

// TestIssue14FocusTodoInputHeartbeatGuardAndSignals 验证问题 14：
// 专注待办页在聚焦输入/编辑/存在草稿期间，后台心跳状态包不得触发页面重建丢失焦点；
// 且双击/点击编辑后 edit signal 与 draft 状态同步。
func TestIssue14FocusTodoInputHeartbeatGuardAndSignals(t *testing.T) {
	a := newTestApp(t)
	a.Page = PageFocus60

	// 聚焦输入框时必须抑制后台心跳刷新
	a.todoInputFocused60 = true
	if a.shouldRefreshForPacket(map[string]any{"settings": map[string]any{}}, true, "") {
		t.Fatal("待办输入框聚焦期间 shouldRefreshForPacket 必须返回 false")
	}

	// 失焦但存在未发送草稿时仍应保护输入状态
	a.todoInputFocused60 = false
	a.todoDraft60 = "写完回归测试"
	if a.shouldRefreshForPacket(map[string]any{"settings": map[string]any{}}, true, "") {
		t.Fatal("待办存在未发送草稿期间 shouldRefreshForPacket 必须返回 false")
	}

	// 行内编辑模式期间同样抑制心跳刷新
	a.todoDraft60 = ""
	a.todoEditID60 = "todo-1"
	if a.shouldRefreshForPacket(map[string]any{"settings": map[string]any{}}, true, "") {
		t.Fatal("待办行内编辑期间 shouldRefreshForPacket 必须返回 false")
	}

	// 空闲后恢复正常刷新
	a.todoEditID60 = ""
	if !a.shouldRefreshForPacket(map[string]any{"settings": map[string]any{}}, true, "") {
		t.Fatal("待办编辑结束后应恢复心跳刷新")
	}
	// 保存、删除或退出页面后，不得留下新引入的焦点标志阻止后续心跳。
	a.todoEditDraftSig60 = ui.NewSignal("编辑内容")
	a.todoInputFocused60 = true
	a.todoEditID60 = "todo-1"
	a.onCommand = func(string, any) {}
	a.todoEditDraft60 = "保存内容"
	a.saveEditedFocusTodo60(goTodo{ID: "todo-1", Title: "原标题"})
	if a.todoInputFocused60 || a.todoEditDraftSig60.Peek() != "" {
		t.Fatal("保存待办后未释放编辑焦点与持久信号")
	}
	a.todoEditID60, a.todoEditDraft60, a.todoInputFocused60 = "todo-2", "删除内容", true
	a.deleteFocusTodo60(goTodo{ID: "todo-2"})
	if a.todoInputFocused60 || a.todoEditID60 != "" {
		t.Fatal("删除正在编辑的待办后未释放焦点")
	}
	a.todoInputFocused60 = true
	a.dismissPageDialogs60()
	if a.todoInputFocused60 || a.todoEditDraftSig60.Peek() != "" {
		t.Fatal("退出页面后未释放待办编辑状态")
	}
}
