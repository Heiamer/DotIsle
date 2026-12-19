package ui

import (
	"errors"
	"os"
	"strings"

	"dotisle/settings/diagnostics"
	"dotisle/settings/island"
	"github.com/egoist/mygo"
)

func friendlyTransportReason(err error) string {
	if err == nil {
		return ""
	}
	raw := mapUIError("请求", err).Raw
	lower := strings.ToLower(raw)
	switch {
	case strings.Contains(raw, "未连接") || strings.Contains(lower, "not connected") || strings.Contains(lower, "offline"):
		return "灵动岛未连接"
	case errors.Is(err, os.ErrDeadlineExceeded) || strings.Contains(lower, "timeout") || strings.Contains(lower, "deadline"):
		return "请求超时"
	case strings.Contains(lower, "pipe") || strings.Contains(lower, "eof") || strings.Contains(lower, "closed"):
		return "连接已中断"
	default:
		return "通信异常"
	}
}

func friendlyTransportError(name string, err error) string {
	reason := friendlyTransportReason(err)
	if name == "aiQuotaRefresh" {
		switch reason {
		case "灵动岛未连接":
			return "刷新失败：灵动岛未连接，请先启动主程序后重试"
		case "请求超时":
			return "刷新超时，请稍后重试"
		default:
			return "刷新失败，请检查灵动岛连接后重试"
		}
	}
	switch reason {
	case "灵动岛未连接":
		return "灵动岛未连接，请先启动主程序后重试"
	case "请求超时":
		return "请求超时，请稍后重试"
	default:
		return "连接灵动岛失败，请稍后重试"
	}
}

func (a *App) inlineTransportError(source, action string, err error) string {
	ue := mapUIError(action, err)
	reason := friendlyTransportReason(err)
	summary := reason
	if action != "" && reason != "" {
		summary = action + "：" + reason
	}
	logMappedError(source, diagnostics.UserError{Summary: summary, Raw: ue.Raw})
	a.recordErrorDetail(source, summary, ue.Raw)
	return reason
}

// ReportError displays an error from an embedded native module on the UI thread
// and records it in the persistent error drawer.
func (a *App) ReportError(message string) { a.ReportErrorFrom("运行错误", message) }

// ReportErrorFrom records a categorized error in the persistent error drawer
// and surfaces a plain Chinese transient toast notification.
func (a *App) ReportErrorFrom(source, message string) {
	a.reportBackendError(source, "运行", message)
}

// command returns pipe and application failures to the main thread. An accepted
// moduleApply must close this process so the updater can release its loaded DLLs.
func (a *App) command(name string, value any) {
	if a.onCommand != nil {
		a.onCommand(name, value)
		return
	}
	if a.Win == nil {
		return
	}
	a.startAsync(func() {
		reply, err := island.Request(name, value)
		a.applyAsync(func() {
			if a.applyCommandReply(name, reply, err) {
				mygo.App.Quit()
			}
		})
	})
}

// applyCommandReply reports a failure and returns whether this center must exit.
// A missing success field is not an acknowledgement of a mutation.
func (a *App) applyCommandReply(name string, reply map[string]any, err error) bool {
	if name == "updateReview" {
		a.updateReviewLoading = false
	}
	if name == "updateDownload" {
		a.updateDownloading = false
	}
	if name == "aiQuotaRefresh" {
		a.quotaRefreshing = false
	}
	if err != nil {
		ue := mapUIError("请求", err)
		summary := ue.Summary
		if summary == "" {
			summary = friendlyTransportError(name, err)
		}
		logMappedError("指令 "+name, diagnostics.UserError{Summary: summary, Raw: ue.Raw})
		a.recordErrorDetail("指令 "+name, summary, ue.Raw)
		toastSummary := summary
		if name == "aiQuotaRefresh" {
			toastSummary = friendlyTransportError(name, err)
		}
		a.pushToast(toastSummary)
		return false
	}
	if reply["success"] != true {
		rawMsg := stateString(reply, "", "message")
		if rawMsg == "" {
			rawMsg = "操作未成功，请重试。"
		}
		a.reportBackendError("指令 "+name, "操作", rawMsg)
		return false
	}
	switch name {
	case "pluginActionInvoke":
		a.pushToast(stateString(reply, "插件操作已提交", "message"))
	case "pluginInstall":
		a.pushToast("插件已导入")
	case "aiQuotaRefresh":
		a.pushToast("AI 额度已刷新")
	case "aiQuotaSourceTrigger":
		a.pushToast(stateString(reply, "余额检测方式已保存", "message"))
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
	case "renderRetry":
		a.pushToast("已触发灵动岛渲染重试")
	}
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
	}
	if reminders, ok := reply["reminderPlugins"]; ok {
		if a.State == nil {
			a.State = map[string]any{}
		}
		a.State["reminderPlugins"] = reminders
		a.pushToast("已保存")
	}
	if today, ok := reply["hydrationToday"]; ok {
		if a.State == nil {
			a.State = map[string]any{}
		}
		a.State["hydrationToday"] = today
		a.pushToast(stateString(reply, "已记录喝水", "message"))
	}
	return name == "moduleApply"
}
