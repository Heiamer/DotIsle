package ui

import (
	"dotisle/settings/island"
	"github.com/egoist/mygo"
)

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
	if err != nil {
		a.reportMappedError("指令 "+name, "请求", err)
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
