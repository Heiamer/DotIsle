package localapi

// Public feature commands use the same validation and handlers as the native UI.
var featureCommands = map[string][]string{
	"island":        {"toggleVisibility", "expand", "collapse", "islandSelect", "islandCycle", "dismissNotice", "islandPreview", "updatePersistent", "gesturePractice", "identifyMonitors"},
	"media":         {"media", "favorite", "neteaseEnableSilent", "playbackProgressPreview"},
	"timers":        {"timerCreate", "timerAction", "timerWorkflowEdit", "workflowTemplateSave", "workflowTemplateDelete", "focusResume", "focusResumeDismiss"},
	"todos":         {"todos", "todoSave", "todoRestore", "todoComplete", "todoDelete", "todoSnooze", "quickReminderPreview", "quickReminderCommit"},
	"notifications": {"toggleNotifications", "notificationPreview", "notificationSourceIcon", "historyClear", "historyOpen", "soundPreview", "deviceSoundPreview", "devicePreview", "osdPreview", "soundSelect", "resetBuiltinSounds", "appRuleSave", "appRuleAction", "appRuleClearUsage", "foregroundInfo", "imConfigure", "imRefresh", "imFocus", "imDismiss"},
	"system":        {"toggleMicMute", "widgetVolume", "weatherSetCity", "weatherLocate", "weatherRefresh", "collectLogs", "synchronize", "clearError", "usbList", "usbEject", "usbOpen", "systemToggleStatus", "systemToggle", "audioOutputList", "audioOutputSwitch", "bluetoothDeviceList", "bluetoothDeviceControl"},
	"settings":      {"settings", "settingsFocus", "update", "reloadSettings", "resetMotion", "resetAppearance", "resetSettingsColors", "toggleAutoStart", "hotkeyStatus", "hotkeyUpdate", "hotkeyReset"},
	"extensions":    {"extensionSetEnabled", "reminderPluginConfigure", "hydrationRecord", "aiQuotaConfigure", "aiQuotaRefresh", "aiQuotaSourceAdd", "aiQuotaSourceRemove", "aiQuotaSourceTrigger", "aiSessionConfigure", "aiSessionRefresh", "aiSessionRespond", "aiSessionFocus", "aiSessionInstallHook", "calendarConfigure", "calendarRefresh", "calendarSourceAdd", "calendarSourceRemove", "calendarTestSource", "calendarOpenMeeting", "mailNotify", "pluginCardsRefresh", "pluginInstall", "pluginEnable", "pluginRemove", "pluginActionInvoke"},
	"widgets":       {"widgetAdd", "widgetUpdate", "widgetRemove", "widgetDeckApply", "widgetLaunch", "widgetPeekToggle", "overviewWidgetSet", "overviewWidgetRemove"},
	"productivity":  {"shelfAdd", "shelfRemove", "shelfClear", "shelfOpen", "shelfReveal", "shelfDragOut", "shelfCopyToClipboard", "shelfPruneMissing", "shelfPruneExpired", "shelfPin", "clipboardCapture", "clipboardSearch", "clipboardCopy", "clipboardPaste", "clipboardDragOut", "clipboardPin", "clipboardRemove", "clipboardClear", "inboxMarkRead", "inboxMarkAllRead", "inboxRemove", "inboxClear", "inboxAction", "inboxRefresh"},
	"updates":       {"updateChannel", "updateSource", "updateCheck", "updateDownload", "updateCancel", "updateReview", "updateInstall", "updateSkip", "updateUnskip"},
	"modules":       {"moduleRefresh", "moduleStage", "moduleApply", "moduleCancel", "moduleRollback"},
}

var publicCommands = func() map[string]bool {
	allowed := make(map[string]bool)
	for _, group := range featureCommands {
		for _, name := range group {
			allowed[name] = true
		}
	}
	return allowed
}()
