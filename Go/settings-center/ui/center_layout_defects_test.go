package ui

import (
	"slices"
	"testing"

	"github.com/egoist/mygo/ui"
)

// TestHealthNavigationAndInPageToggleRetention 覆盖缺陷 #1：
// 仅开久坐提醒、仅开喝水提醒、双开后页内关喝水、双关防踢出与手动离开后收敛。
func TestHealthNavigationAndInPageToggleRetention(t *testing.T) {
	a, tt := navigationTester60(t)
	reminders := map[string]any{
		"hydration": map[string]any{"enabled": false},
		"sedentary": map[string]any{"enabled": true},
	}
	packet := map[string]any{
		"settings":        map[string]any{"MailExtensionEnabled": false},
		"reminderPlugins": reminders,
	}
	a.ApplyPacket(packet, true, "")
	tt.Frame()

	// 1. 仅开久坐提醒时，侧栏出现「健康提醒」且点击进入 PageHydration60 不得回弹
	if !a.extensionEnabled(PageHydration60) {
		t.Fatal("仅开久坐提醒时 extensionEnabled(PageHydration60) 应为 true")
	}
	if a.hubModuleEnabled("hydration") {
		t.Fatal("仅开久坐提醒时喝水模块独立开关状态应为 false")
	}
	if !a.hubModuleEnabled("sedentary") {
		t.Fatal("仅开久坐提醒时久坐模块独立开关状态应为 true")
	}
	a.navigate(PageHydration60)
	if a.Page != PageHydration60 {
		t.Fatalf("仅开久坐时进入健康提醒页被错误回弹到 page=%d", a.Page)
	}
	a.ApplyPacket(packet, true, "")
	if a.Page != PageHydration60 {
		t.Fatalf("状态回推后健康提醒页被错误踢出到 page=%d", a.Page)
	}

	// 2. 双开后在健康页内关闭喝水，继续保留在健康页；再关闭久坐（双关）时因处于页内操作同样不得粗暴踢出
	reminders["hydration"] = map[string]any{"enabled": true}
	a.ApplyPacket(packet, true, "")
	tt.Frame()

	var sent []map[string]any
	a.onCommand = func(cmd string, v any) {
		if cmd == "reminderPluginConfigure" {
			sent = append(sent, v.(map[string]any))
		}
	}
	btn, ok := tt.AccessByRole(ui.RoleButton, "喝水定时提醒")
	if !ok || btn.Disabled {
		t.Fatal("未找到可操作的喝水提醒开关")
	}
	tt.ClickAt(btn.Bounds.Center())
	tt.Frame()
	if len(sent) != 1 || sent[0]["id"] != "hydration" || sent[0]["enabled"] != false {
		t.Fatalf("喝水提醒页内开关未下发关闭指令: %v", sent)
	}
	reminders["hydration"] = map[string]any{"enabled": false}
	a.ApplyPacket(packet, true, "")
	if a.Page != PageHydration60 {
		t.Fatalf("页内关闭喝水后（久坐仍开）被错误踢出到 page=%d", a.Page)
	}

	// 再在页内关闭久坐，双关后由于页内防踢出标记仍在，不得立即踢回灵动岛页
	tt.Frame()
	btn, ok = tt.AccessByRole(ui.RoleButton, "久坐定时提醒")
	if !ok || btn.Disabled {
		t.Fatal("未找到可操作的久坐提醒开关")
	}
	tt.ClickAt(btn.Bounds.Center())
	tt.Frame()
	if len(sent) != 2 || sent[1]["id"] != "sedentary" || sent[1]["enabled"] != false {
		t.Fatalf("久坐提醒页内开关未下发关闭指令: %v", sent)
	}
	reminders["sedentary"] = map[string]any{"enabled": false}
	a.ApplyPacket(packet, true, "")
	if a.Page != PageHydration60 {
		t.Fatalf("页内双关健康提醒时被立即踢出到 page=%d", a.Page)
	}

	// 3. 用户手动离开后，再次尝试导航回双关的健康页应由导航守卫收敛回灵动岛页
	a.navigate(PageIsland60)
	a.navigate(PageHydration60)
	if a.Page != PageIsland60 {
		t.Fatalf("双关后离开再重入健康页应回弹至 PageIsland60，实际 page=%d", a.Page)
	}
}

// 页内重新开启此前在功能中心停用的提醒，必须清除布局中对应的禁用标记。
func TestHealthInPageReenableClearsHubDisabledFlag(t *testing.T) {
	a, tt := navigationTester60(t)
	a.layout.DisabledModules = map[string]bool{"hydration": true}
	reminders := map[string]any{
		"hydration": map[string]any{"enabled": false},
		"sedentary": map[string]any{"enabled": true},
	}
	packet := map[string]any{"settings": map[string]any{}, "reminderPlugins": reminders}
	a.ApplyPacket(packet, true, "")
	a.navigate(PageHydration60)
	tt.Frame()
	calls := 0
	a.onCommand = func(cmd string, value any) {
		payload, _ := value.(map[string]any)
		if cmd != "reminderPluginConfigure" || payload["id"] != "hydration" || payload["enabled"] != true {
			t.Fatalf("unexpected command %s %v", cmd, value)
		}
		calls++
	}
	btn, ok := tt.AccessByRole(ui.RoleButton, "喝水定时提醒")
	if !ok || btn.Disabled {
		t.Fatal("未找到可操作的喝水提醒开关")
	}
	tt.ClickAt(btn.Bounds.Center())
	tt.Frame()
	reminders["hydration"] = map[string]any{"enabled": true}
	a.ApplyPacket(packet, true, "")
	if calls != 1 || a.layout.DisabledModules["hydration"] || !a.hubModuleEnabled("hydration") {
		t.Fatalf("页内开启后功能中心仍保留禁用态: calls=%d disabled=%v", calls, a.layout.DisabledModules)
	}
}

// TestHubHealthReenableClearsLegacyDisabledModules 覆盖缺陷 #1 边界：
// 当历史布局状态中 DisabledModules["hydration"] 或 DisabledModules["sedentary"] 为 true 时，
// 在功能中心通过卡片的 onToggle 重新开启必须清除对应 DisabledModules 标记并下发 extensionSetEnabled。
func TestHubHealthReenableClearsLegacyDisabledModules(t *testing.T) {
	for _, tc := range []struct {
		id     string
		action string
	}{
		{id: "hydration", action: "启用喝水提醒"},
		{id: "sedentary", action: "启用久坐提醒"},
	} {
		t.Run(tc.id, func(t *testing.T) {
			a, tt := navigationTester60(t)
			a.layout.DisabledModules = map[string]bool{tc.id: true}
			reminders := map[string]any{
				"hydration": map[string]any{"enabled": tc.id == "hydration"},
				"sedentary": map[string]any{"enabled": tc.id == "sedentary"},
			}
			packet := map[string]any{
				"settings":        map[string]any{"MailExtensionEnabled": false},
				"reminderPlugins": reminders,
			}
			a.ApplyPacket(packet, true, "")
			tt.Frame()

			if a.hubModuleEnabled(tc.id) {
				t.Fatalf("DisabledModules[%q]=true 时 hubModuleEnabled 应为 false", tc.id)
			}

			var cmds []map[string]any
			a.onCommand = func(cmd string, v any) {
				if cmd == "extensionSetEnabled" {
					cmds = append(cmds, v.(map[string]any))
				}
			}

			clickHubAction(t, tt, "筛选 健康与生态", tc.action)
			if a.layout.DisabledModules[tc.id] {
				t.Fatalf("在功能中心点击开启 %q 后未清除 DisabledModules 遗留状态", tc.id)
			}
			if len(cmds) != 1 || cmds[0]["id"] != tc.id || cmds[0]["enabled"] != true {
				t.Fatalf("在功能中心开启 %q 下发命令错误: %+v", tc.id, cmds)
			}
			if !a.hubModuleEnabled(tc.id) {
				t.Fatalf("清除 DisabledModules[%q] 且后端插件已启用后，hubModuleEnabled 应恢复为 true", tc.id)
			}
		})
	}
}

// TestShelfHubDualDisableAndInPageRetention 覆盖缺陷 #2：
// 功能中心关闭暂存架必须同时关闭 FileShelfEnabled 与 ClipboardHistoryEnabled，
// 且在暂存页内关闭文件暂存架时不得立即踢出当前页。
func TestShelfHubDualDisableAndInPageRetention(t *testing.T) {
	a, tt := navigationTester60(t)
	settings := map[string]any{
		"FileShelfEnabled":        true,
		"ClipboardHistoryEnabled": true,
	}
	packet := map[string]any{"settings": settings}
	a.ApplyPacket(packet, true, "")
	tt.Frame()

	// 1. 功能中心关闭 shelf 总开关 -> 双关下发
	updates := map[string]any{}
	a.onCommand = func(cmd string, v any) {
		if cmd == "update" {
			m := v.(map[string]any)
			updates[m["key"].(string)] = m["value"]
		}
	}
	a.setHubModuleEnabled("shelf", false)
	if updates["FileShelfEnabled"] != false || updates["ClipboardHistoryEnabled"] != false {
		t.Fatalf("关闭功能中心暂存架总开关必须同时下发双关，实际 updates=%v", updates)
	}

	// 2. 重新开启文件暂存架（剪贴板关闭）并进入暂存页，在页内关闭文件暂存架不得立即被踢回灵动岛页
	delete(a.layout.DisabledModules, "shelf")
	settings["FileShelfEnabled"] = true
	settings["ClipboardHistoryEnabled"] = false
	a.ApplyPacket(packet, true, "")
	a.navigate(PageShelf60)
	if a.Page != PageShelf60 {
		t.Fatalf("进入暂存与剪贴板页失败，page=%d", a.Page)
	}
	tt.Frame()
	a.retainDisabledPage60 = PageShelf60
	settings["FileShelfEnabled"] = false
	a.ApplyPacket(packet, true, "")
	if a.Page != PageShelf60 {
		t.Fatalf("在暂存页内关闭文件暂存架后被立即踢出到 page=%d", a.Page)
	}

	// 手动离开后，双关态再导航回 PageShelf60 应被守卫回弹至 PageIsland60
	a.navigate(PageIsland60)
	a.navigate(PageShelf60)
	if a.Page != PageIsland60 {
		t.Fatalf("双关离开后再次进入暂存页应收敛至 PageIsland60，实际 page=%d", a.Page)
	}
}

// TestHubMediaModuleRealToggle 覆盖缺陷 #3：
// 功能中心「音乐与歌词」总开关必须读写 MediaEnabled 并下发至主核心，绝非空壳假开关。
func TestHubMediaModuleRealToggle(t *testing.T) {
	a, _ := navigationTester60(t)
	settings := map[string]any{"MediaEnabled": true}
	a.ApplyPacket(map[string]any{"settings": settings}, true, "")
	if !a.hubModuleEnabled("media") {
		t.Fatal("默认 MediaEnabled=true 时 hubModuleEnabled(\"media\") 应为 true")
	}

	var gotKey string
	var gotVal any
	a.onCommand = func(cmd string, v any) {
		if cmd == "update" {
			m := v.(map[string]any)
			gotKey, gotVal = m["key"].(string), m["value"]
		}
	}
	a.setHubModuleEnabled("media", false)
	if gotKey != "MediaEnabled" || gotVal != false {
		t.Fatalf("关闭音乐与歌词模块应下发 MediaEnabled=false，实际 %s=%v", gotKey, gotVal)
	}
	settings["MediaEnabled"] = false
	a.ApplyPacket(map[string]any{"settings": settings}, true, "")
	if a.hubModuleEnabled("media") {
		t.Fatal("MediaEnabled=false 后 hubModuleEnabled(\"media\") 应为 false")
	}

	a.setHubModuleEnabled("media", true)
	if gotKey != "MediaEnabled" || gotVal != true {
		t.Fatalf("开启音乐与歌词模块应下发 MediaEnabled=true，实际 %s=%v", gotKey, gotVal)
	}
}

// TestFocusTodoRowEditAndDelete 覆盖缺陷 #4：
// 生产态专注待办行提供真实可交互的编辑（保存/取消）与删除入口，且不误触整行关联计时。
func TestFocusTodoRowEditAndDelete(t *testing.T) {
	a, tt := navigationTester60(t)
	today, _ := a.todoNow()
	a.ApplyPacket(map[string]any{
		"settings": map[string]any{},
		"todos": []any{
			map[string]any{
				"id":      "todo-1",
				"title":   "旧待办标题",
				"date":    today,
				"time":    "15:30",
				"content": "备注内容",
				"daily":   false,
				"color":   "#2563EB",
			},
		},
	}, true, "")
	a.navigate(PageFocus60)
	tt.Frame()

	var cmds []struct {
		name    string
		payload map[string]any
	}
	a.onCommand = func(name string, v any) {
		m, _ := v.(map[string]any)
		cmds = append(cmds, struct {
			name    string
			payload map[string]any
		}{name, m})
	}

	// 1. 点击编辑按钮进入行内编辑态，不应误触发关联计时
	editBtn, ok := tt.AccessByRole(ui.RoleButton, "编辑待办 旧待办标题")
	if !ok {
		t.Fatal("未找到生产态待办行的「编辑待办」按钮")
	}
	tt.ClickAt(editBtn.Bounds.Center())
	tt.Frame()
	if a.todoEditID60 != "todo-1" || a.todoEditDraft60 != "旧待办标题" {
		t.Fatalf("点击编辑后未进入行内编辑态: id=%q draft=%q", a.todoEditID60, a.todoEditDraft60)
	}
	if a.focusTaskID60 != "" {
		t.Fatalf("点击编辑按钮误触发了整行关联计时: focusTaskID60=%q", a.focusTaskID60)
	}

	// 2. 取消编辑退出编辑态且不派发命令
	cancelBtn, ok := tt.AccessByRole(ui.RoleButton, "取消编辑 旧待办标题")
	if !ok {
		t.Fatal("未找到行内编辑的「取消」按钮")
	}
	tt.ClickAt(cancelBtn.Bounds.Center())
	tt.Frame()
	if a.todoEditID60 != "" || len(cmds) != 0 {
		t.Fatalf("取消编辑异常: id=%q cmds=%v", a.todoEditID60, cmds)
	}

	// 3. 再次编辑并修改标题后保存 -> 派发 todoSave 并保留原字段
	editBtn, _ = tt.AccessByRole(ui.RoleButton, "编辑待办 旧待办标题")
	tt.ClickAt(editBtn.Bounds.Center())
	tt.Frame()
	a.todoEditDraft60 = "更新后的待办标题"
	saveBtn, ok := tt.AccessByRole(ui.RoleButton, "保存待办 旧待办标题")
	if !ok {
		t.Fatal("未找到行内编辑的「保存」按钮")
	}
	tt.ClickAt(saveBtn.Bounds.Center())
	tt.Frame()
	if len(cmds) != 1 || cmds[0].name != "todoSave" || cmds[0].payload["id"] != "todo-1" || cmds[0].payload["title"] != "更新后的待办标题" || cmds[0].payload["time"] != "15:30" {
		t.Fatalf("保存编辑待办派发载荷错误: %+v", cmds)
	}

	// 4. 点击删除按钮 -> 派发 todoDelete 并清理关联计时
	a.focusTaskID60 = "todo-1"
	delBtn, ok := tt.AccessByRole(ui.RoleButton, "删除待办 旧待办标题")
	if !ok {
		t.Fatal("未找到生产态待办行的「删除待办」按钮")
	}
	tt.ClickAt(delBtn.Bounds.Center())
	tt.Frame()
	if len(cmds) != 2 || cmds[1].name != "todoDelete" || cmds[1].payload["id"] != "todo-1" {
		t.Fatalf("删除待办派发载荷错误: %+v", cmds)
	}
	if a.focusTaskID60 != "" {
		t.Fatalf("删除当前关联待办后未清理 focusTaskID60: %q", a.focusTaskID60)
	}
}

// TestSearchSettingsShelfFilteringAndRouting 覆盖缺陷 #6：
// Shell60 搜索「暂存架/剪贴板」在模块开启时跳转至 PageShelf60，
// 关闭时过滤隐藏旧分类且直接打开引导至功能中心 PageModules60。
func TestSearchSettingsShelfFilteringAndRouting(t *testing.T) {
	a, _ := navigationTester60(t)
	settings := map[string]any{
		"FileShelfEnabled":        true,
		"ClipboardHistoryEnabled": false,
	}
	a.ApplyPacket(map[string]any{"settings": settings}, true, "")

	// 开启态：搜索命中并跳转到 PageShelf60（不进入无高亮孤儿设置页）
	matches := a.searchSettings("暂存架", nil)
	if !slices.Contains(matches, tabShelfClipboardInbox) {
		t.Fatalf("暂存架开启时搜索应包含 tabShelfClipboardInbox，实际 %v", matches)
	}
	a.openSettingsSearchMatch(tabShelfClipboardInbox)
	if a.Page != PageShelf60 || !a.shelfConfigOpen60 {
		t.Fatalf("开启态搜索命中应跳转至 PageShelf60 并展开配置，实际 page=%d configOpen=%v", a.Page, a.shelfConfigOpen60)
	}

	// 关闭态：搜索结果过滤掉 tabShelfClipboardInbox，直接打开则引导至功能中心 PageModules60
	a.navigate(PageIsland60)
	a.setHubModuleEnabled("shelf", false)
	settings["FileShelfEnabled"] = false
	settings["ClipboardHistoryEnabled"] = false
	a.ApplyPacket(map[string]any{"settings": settings}, true, "")

	closedMatches := a.searchSettings("暂存架", nil)
	if slices.Contains(closedMatches, tabShelfClipboardInbox) {
		t.Fatalf("暂存架关闭后搜索不应再暴露 tabShelfClipboardInbox，实际 %v", closedMatches)
	}
	a.openSettingsSearchMatch(tabShelfClipboardInbox)
	if a.Page != PageModules60 {
		t.Fatalf("关闭态打开效率工具旧路由应引导至 PageModules60，实际 page=%d", a.Page)
	}
}
