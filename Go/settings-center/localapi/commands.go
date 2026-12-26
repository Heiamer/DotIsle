package localapi

// Public feature commands use the same validation and handlers as the native UI.
var featureCommands = map[string][]string{
	"island":        {"toggleVisibility", "expand", "collapse", "islandSelect", "islandCycle", "dismissNotice", "islandPreview", "updatePersistent", "gesturePractice"},
	"media":         {"media", "favorite", "neteaseEnableSilent", "playbackProgressPreview", "musicLayoutPreview"},
	"timers":        {"timerCreate", "timerAction", "timerWorkflowEdit", "workflowTemplateSave", "workflowTemplateDelete", "focusResume", "focusResumeDismiss"},
	"todos":         {"todos", "todoSave", "todoRestore", "todoComplete", "todoDelete", "todoSnooze", "quickReminderPreview", "quickReminderCommit"},
	"notifications": {"toggleNotifications", "notificationPreview", "notificationSourceIcon", "notificationRecoverPermission", "historyClear", "historyOpen", "soundPreview", "deviceSoundPreview", "devicePreview", "osdPreview", "soundSelect", "resetBuiltinSounds", "appRuleSave", "appRuleAction", "appRuleClearUsage", "foregroundInfo", "imConfigure", "imRefresh", "imFocus", "imDismiss"},
	"system":        {"toggleMicMute", "widgetVolume", "audioOutputList", "audioOutputSetDefault", "weatherSetCity", "weatherLocate", "weatherRefresh", "collectLogs", "synchronize", "clearError", "usbList", "usbEject", "usbOpen", "systemToggleStatus", "systemToggle"},
	"settings":      {"settings", "settingsFocus", "update", "reloadSettings", "resetMotion", "resetAppearance", "resetSettingsColors", "toggleAutoStart", "hotkeyStatus", "hotkeyUpdate", "hotkeyReset"},
	"extensions":    {"extensionSetEnabled", "reminderPluginConfigure", "hydrationRecord", "aiQuotaConfigure", "aiQuotaRefresh", "aiQuotaSourceAdd", "aiQuotaSourceRemove", "aiQuotaSourceTrigger", "aiSessionConfigure", "aiSessionRefresh", "aiSessionRespond", "aiSessionFocus", "calendarConfigure", "calendarRefresh", "calendarSourceAdd", "calendarSourceRemove", "calendarOpenMeeting", "mailNotify", "pluginCardsRefresh", "pluginInstall", "pluginEnable", "pluginRemove", "pluginActionInvoke"},
	"widgets":       {"widgetAdd", "widgetUpdate", "widgetRemove", "widgetLaunch", "overviewWidgetSet", "overviewWidgetRemove"},
	"productivity":  {"shelfAdd", "shelfRemove", "shelfClear", "shelfOpen", "shelfReveal", "shelfDragOut", "clipboardCapture", "clipboardCopy", "clipboardPin", "clipboardRemove", "clipboardClear", "inboxMarkRead", "inboxMarkAllRead", "inboxRemove", "inboxClear", "inboxAction", "inboxRefresh", "inboxMuteApp"},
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
