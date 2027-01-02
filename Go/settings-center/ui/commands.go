package ui

import (
	"context"
	"errors"
	"fmt"
	"io"
	"os"
	"strings"

	"dotisle/settings/diagnostics"
	"github.com/egoist/mygo"
)

// localizeIPCError 将底层管道与系统 IPC 错误映射为面向用户的规范简体中文提示，
// 原始英文错误仍由调用方记录在诊断日志中供排障使用。
func localizeIPCError(err error) string {
	if err == nil {
		return ""
	}
	if errors.Is(err, context.DeadlineExceeded) || os.IsTimeout(err) {
		return "与灵动岛通信超时，请稍后重试"
	}
	if errors.Is(err, context.Canceled) {
		return "请求已取消"
	}
	if errors.Is(err, io.EOF) || errors.Is(err, io.ErrUnexpectedEOF) {
		return "与灵动岛的连接已断开，请确认主程序正在运行"
	}
	if errors.Is(err, os.ErrNotExist) {
		return "未连接到灵动岛主程序，请先启动点屿"
	}
	if errors.Is(err, os.ErrPermission) {
		return "无权访问灵动岛通信通道，请检查运行权限"
	}
	raw := strings.TrimSpace(err.Error())
	low := strings.ToLower(raw)
	switch {
	case strings.Contains(low, "cannot find the file"),
		strings.Contains(low, "no such file"),
		strings.Contains(low, "pipe is being closed"),
		strings.Contains(low, "all pipe instances are busy"):
		return "未连接到灵动岛主程序，请先启动点屿"
	case strings.Contains(low, "timeout"),
		strings.Contains(low, "timed out"),
		strings.Contains(low, "deadline exceeded"):
		return "与灵动岛通信超时，请稍后重试"
	case strings.Contains(low, "broken pipe"),
		strings.Contains(low, "pipe has been ended"),
		strings.Contains(low, "eof"),
		strings.Contains(low, "connection reset"),
		strings.Contains(low, "connection refused"):
		return "与灵动岛的连接已中断，请稍后重试"
	case strings.Contains(low, "access is denied"),
		strings.Contains(low, "permission denied"):
		return "无权访问灵动岛通信通道，请检查运行权限"
	case strings.Contains(low, "invalid character"),
		strings.Contains(low, "unexpected end of json"):
		return "灵动岛返回数据格式异常，请稍后重试"
	}
	for _, r := range raw {
		if r >= 0x4E00 && r <= 0x9FFF {
			return raw
		}
	}
	return "与灵动岛通信失败，请确认主程序正在运行后重试"
}

// ReportError displays an error from an embedded native module on the UI thread.
func (a *App) ReportError(message string) {
	a.RecordRuntimeError(diagnostics.CategoryWidget, "DESKTOP_BRIDGE_ERROR", message, "ReportError")
	a.pushToast(message)
}

// command returns pipe and application failures to the main thread. An accepted
// moduleApply must close this process so the updater can release its loaded DLLs.
func (a *App) command(name string, value any) {
	a.recordBreadcrumb("ipc", name, fmt.Sprintf("connected=%v", a.Connected), true)
	if a.onCommand != nil {
		a.onCommand(name, value)
		return
	}
	if a.Win == nil && a.onAsyncRequest == nil {
		return
	}
	a.startAsync(func() {
		reply, err := a.requestIslandAsync(name, value)
		a.applyAsync(func() {
			if a.applyCommandReply(name, reply, err) {
				mygo.App.Quit()
			}
		})
	}, func(any) {
		a.resetCommandState(name)
		a.pushToast("执行命令时发生内部异常，请重试。")
	})
}

func (a *App) resetCommandState(name string) {
	if name == "updateReview" {
		a.updateReviewLoading = false
	}
	if name == "updateDownload" {
		a.updateDownloading = false
	}
}

// applyCommandReply reports a failure and returns whether this center must exit.
// A missing success field is not an acknowledgement of a mutation.
func (a *App) applyCommandReply(name string, reply map[string]any, err error) bool {
	a.resetCommandState(name)
	if err != nil {
		a.RecordRuntimeError(diagnostics.CategoryIPC, "COMMAND_REQUEST_FAILED", err.Error(), name)
		a.pushToast("请求失败：" + localizeIPCError(err))
		return false
	}
	if reply["success"] != true {
		failDirty := false
		for _, key := range []string{"imMessages", "moduleManagement", "moduleVersions"} {
			if snap, ok := reply[key]; ok {
				if a.State == nil {
					a.State = map[string]any{}
				}
				a.State[key] = snap
				failDirty = true
			}
		}
		if failDirty {
			a.Refresh()
		}
		message := stateString(reply, "", "message")
		if message == "" {
			message = stateString(reply, "操作未成功，请重试。", "error")
		}
		a.RecordRuntimeError(diagnostics.CategoryIPC, "COMMAND_REJECTED", message, name)
		a.recordBreadcrumb("ipc", name, "rejected: "+message, false)
		a.pushToast(fmt.Sprintf("操作失败：%s", message))
		return false
	}
	a.recordBreadcrumb("ipc", name, "ok", true)
	switch name {
	case "identifyMonitors":
		a.pushToast(stateString(reply, "已发送屏幕识别请求", "message"))
	case "hotkeyUpdate", "hotkeyReset":
		a.pushToast(stateString(reply, "全局快捷键已更新", "message"))
	case "pluginActionInvoke":
		a.pushToast(stateString(reply, "插件操作已提交", "message"))
	case "pluginInstall":
		a.pushToast("插件已导入")
	case "pluginCardsRefresh":
		a.pushToast(stateString(reply, "已重新扫描轻量插件卡片", "message"))
	case "aiQuotaSourceTrigger":
		a.pushToast(stateString(reply, "余额检测方式已保存", "message"))
	case "aiSessionConfigure":
		a.pushToast(stateString(reply, "已保存 AI 会话追踪设置", "message"))
	case "aiSessionRespond":
		a.pushToast(stateString(reply, "审批操作已提交", "message"))
	case "aiSessionFocus":
		a.pushToast(stateString(reply, "已切换到目标窗口", "message"))
	case "calendarConfigure", "calendarRefresh", "calendarSourceAdd", "calendarSourceRemove", "calendarOpenMeeting":
		a.pushToast(stateString(reply, "已更新日历同步配置", "message"))
	case "imConfigure":
		a.pushToast(stateString(reply, "已保存 IM 消息聚合设置", "message"))
	case "imRefresh":
		a.pushToast(stateString(reply, "已刷新 IM 消息聚合状态", "message"))
	case "imFocus":
		a.pushToast(stateString(reply, "已跳回原窗口", "message"))
	case "imDismiss":
		a.pushToast(stateString(reply, "已标记未读会话为已读", "message"))
	case "shelfClear", "clipboardClear", "inboxMarkAllRead", "inboxRefresh", "inboxClear":
		a.pushToast(stateString(reply, "操作已完成", "message"))
	case "moduleApply":
		if reply["shouldExitForApply"] != true {
			if msg := stateString(reply, "", "message"); msg != "" {
				a.pushToast(msg)
			}
		}
	case "updateReview":
		version, channel := stateString(reply, "", "version"), stateString(reply, "", "channel")
		if version == "" || (channel != "stable" && channel != "beta") {
			a.pushToast("更新信息不完整，请重新检查。")
			return false
		}
		a.updateNotes = &updateNotes{version: version, channel: channel, source: stateString(reply, "", "source"),
			paragraphs: notesParagraphs(stateString(reply, "", "releaseNotes"))}
		a.Refresh()
	case "updateDownload":
		a.updateNotes = nil
		a.Refresh()
	}
	dirty := false
	if plugins, ok := reply["plugins"]; ok {
		if a.State == nil {
			a.State = map[string]any{}
		}
		next := make(map[string]any, len(a.State)+1)
		for key, value := range a.State {
			next[key] = value
		}
		next["plugins"] = plugins
		a.State = next
		dirty = true
	}
	if reminders, ok := reply["reminderPlugins"]; ok {
		if a.State == nil {
			a.State = map[string]any{}
		}
		a.State["reminderPlugins"] = reminders
		a.pushToast("已保存")
		dirty = true
	}
	if today, ok := reply["hydrationToday"]; ok {
		if a.State == nil {
			a.State = map[string]any{}
		}
		a.State["hydrationToday"] = today
		a.pushToast(stateString(reply, "已记录喝水", "message"))
		dirty = true
	}
	if quota, ok := reply["aiQuota"]; ok {
		if a.State == nil {
			a.State = map[string]any{}
		}
		a.State["aiQuota"] = quota
		dirty = true
	}
	if sessions, ok := reply["aiSessions"]; ok {
		if a.State == nil {
			a.State = map[string]any{}
		}
		a.State["aiSessions"] = sessions
		dirty = true
	}
	if cal, ok := reply["calendarSync"]; ok {
		if a.State == nil {
			a.State = map[string]any{}
		}
		a.State["calendarSync"] = cal
		dirty = true
	}
	if imMessages, ok := reply["imMessages"]; ok {
		if a.State == nil {
			a.State = map[string]any{}
		}
		a.State["imMessages"] = imMessages
		dirty = true
	}
	if pluginCards, ok := reply["pluginCards"]; ok {
		if a.State == nil {
			a.State = map[string]any{}
		}
		a.State["pluginCards"] = pluginCards
		dirty = true
	}
	for _, key := range []string{"fileShelf", "clipboardHistory", "notificationInbox", "moduleManagement", "moduleVersions"} {
		if snap, ok := reply[key]; ok {
			if a.State == nil {
				a.State = map[string]any{}
			}
			a.State[key] = snap
			dirty = true
		}
	}
	if dirty {
		a.Refresh()
	}
	return name == "moduleApply" && reply["shouldExitForApply"] == true
}
