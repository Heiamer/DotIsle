package ui

import (
	"dotisle/settings/i18n"
	"fmt"

	"dotisle/settings/diagnostics"
	"github.com/egoist/mygo"
)

// ReportError displays an error from an embedded native module on the UI thread.
func (a *App) ReportError(message string) {
	a.RecordRuntimeError(diagnostics.CategoryWidget, "DESKTOP_BRIDGE_ERROR", message, "ReportError")
	a.pushToast(message)
}

// command returns pipe and application failures to the main thread. An accepted
// moduleApply must close this process so the updater can release its loaded DLLs.
func (a *App) command(name string, value any) {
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
		a.pushToast(tr(i18n.KeyUiCommandsA5ead683))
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
		a.pushToast(tr(i18n.KeyUiCommands2b50c241) + err.Error())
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
			message = stateString(reply, tr(i18n.KeyUiCommandsC571e7e9), "error")
		}
		a.RecordRuntimeError(diagnostics.CategoryIPC, "COMMAND_REJECTED", message, name)
		a.pushToast(fmt.Sprintf(tr(i18n.KeyUiCommands4b3a0a66), message))
		return false
	}
	switch name {
	case "pluginActionInvoke":
		a.pushToast(stateString(reply, tr(i18n.KeyUiCommands96afc270), "message"))
	case "pluginInstall":
		a.pushToast(tr(i18n.KeyUiCommands6796451a))
	case "pluginCardsRefresh":
		a.pushToast(stateString(reply, tr(i18n.KeyUiCommands322d5382), "message"))
	case "aiQuotaSourceTrigger":
		a.pushToast(stateString(reply, tr(i18n.KeyUiCommands0ced3cdb), "message"))
	case "aiSessionConfigure":
		a.pushToast(stateString(reply, tr(i18n.KeyUiCommandsCfb3b173), "message"))
	case "aiSessionRespond":
		a.pushToast(stateString(reply, tr(i18n.KeyUiCommandsC76cbea6), "message"))
	case "aiSessionFocus":
		a.pushToast(stateString(reply, tr(i18n.KeyUiCommandsA14fc091), "message"))
	case "calendarConfigure", "calendarRefresh", "calendarSourceAdd", "calendarSourceRemove", "calendarOpenMeeting":
		a.pushToast(stateString(reply, tr(i18n.KeyUiCommandsCc4ee048), "message"))
	case "imConfigure":
		a.pushToast(stateString(reply, tr(i18n.KeyUiCommands341a82e5), "message"))
	case "imRefresh":
		a.pushToast(stateString(reply, tr(i18n.KeyUiCommands7ed64550), "message"))
	case "imFocus":
		a.pushToast(stateString(reply, tr(i18n.KeyUiCommands189cb635), "message"))
	case "imDismiss":
		a.pushToast(stateString(reply, tr(i18n.KeyUiCommandsB5e65c64), "message"))
	case "shelfClear", "clipboardClear", "inboxMarkAllRead", "inboxRefresh", "inboxClear":
		a.pushToast(stateString(reply, tr(i18n.KeyUiCommands43afc7c5), "message"))
	case "moduleApply":
		if reply["shouldExitForApply"] != true {
			if msg := stateString(reply, "", "message"); msg != "" {
				a.pushToast(msg)
			}
		}
	case "updateReview":
		version, channel := stateString(reply, "", "version"), stateString(reply, "", "channel")
		if version == "" || (channel != "stable" && channel != "beta") {
			a.pushToast(tr(i18n.KeyUiCommands99cd604e))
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
		a.pushToast(tr(i18n.KeyUiCommandsCdfab96f))
		dirty = true
	}
	if today, ok := reply["hydrationToday"]; ok {
		if a.State == nil {
			a.State = map[string]any{}
		}
		a.State["hydrationToday"] = today
		a.pushToast(stateString(reply, tr(i18n.KeyUiCommandsC80832f5), "message"))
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
