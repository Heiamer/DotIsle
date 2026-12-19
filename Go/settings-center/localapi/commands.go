package localapi

// Public feature commands use the same validation and handlers as the native UI.
var featureCommands = map[string][]string{
	"island":        {"toggleVisibility", "expand", "collapse", "islandSelect", "islandCycle", "dismissNotice", "islandPreview", "updatePersistent", "gesturePractice"},
	"media":         {"media", "favorite", "neteaseEnableSilent", "playbackProgressPreview", "musicLayoutPreview"},
	"timers":        {"timerCreate", "timerAction", "timerWorkflowEdit", "workflowTemplateSave", "workflowTemplateDelete", "focusResume", "focusResumeDismiss"},
	"todos":         {"todos", "todoSave", "todoRestore", "todoComplete", "todoDelete", "todoSnooze", "quickReminderPreview", "quickReminderCommit"},
	"notifications": {"toggleNotifications", "notificationPreview", "notificationRecheck", "notificationSourceIcon", "historyClear", "historyOpen", "historyMarkRead", "historyMarkAllRead", "historyDismiss", "soundPreview", "deviceSoundPreview", "devicePreview", "osdPreview", "soundSelect", "resetBuiltinSounds", "appRuleSave", "appRuleAction", "appRuleClearUsage", "foregroundInfo"},
	"system":        {"toggleMicMute", "widgetVolume", "weatherSetCity", "weatherLocate", "weatherRefresh", "collectLogs", "synchronize", "clearError"},
	"settings":      {"settings", "settingsFocus", "settingsNotifications", "update", "resetMotion", "resetAppearance", "resetSettingsColors", "toggleAutoStart"},
	"extensions":    {"extensionSetEnabled", "reminderPluginConfigure", "hydrationRecord", "aiQuotaConfigure", "aiQuotaRefresh", "aiQuotaSourceAdd", "aiQuotaSourceRemove", "aiQuotaSourceTrigger", "pluginInstall", "pluginEnable", "pluginRemove", "pluginActionInvoke"},
	"widgets":       {"widgetAdd", "widgetUpdate", "widgetRemove", "widgetLaunch", "overviewWidgetSet", "overviewWidgetRemove"},
	"shelf":         {"shelfAdd", "shelfRemove", "shelfClear", "shelfSetMode"},
	"updates":       {"updateChannel", "updateSource", "updateCheck", "updateDownload", "updateCancel", "updateReview", "updateInstall"},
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
