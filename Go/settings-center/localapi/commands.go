package localapi

import (
	"encoding/json"
	"errors"
	"strings"
)

// Public feature commands use the same validation and handlers as the native UI.
var featureCommands = map[string][]string{
	"island":        {"toggleVisibility", "expand", "collapse", "islandSelect", "islandCycle", "dismissNotice", "islandPreview", "updatePersistent", "gesturePractice"},
	"media":         {"media", "favorite", "neteaseEnableSilent", "playbackProgressPreview", "musicLayoutPreview"},
	"timers":        {"timerCreate", "timerAction", "timerWorkflowEdit", "workflowTemplateSave", "workflowTemplateDelete", "focusResume", "focusResumeDismiss"},
	"todos":         {"todos", "todoSave", "todoRestore", "todoComplete", "todoDelete", "todoSnooze", "quickReminderPreview", "quickReminderCommit"},
	"notifications": {"toggleNotifications", "notificationPreview", "notificationSourceIcon", "historyClear", "historyOpen", "soundPreview", "deviceSoundPreview", "devicePreview", "osdPreview", "soundSelect", "resetBuiltinSounds", "appRuleSave", "appRuleAction", "appRuleClearUsage", "foregroundInfo", "imConfigure", "imRefresh", "imFocus", "imDismiss"},
	"system":        {"toggleMicMute", "widgetVolume", "weatherSetCity", "weatherLocate", "weatherRefresh", "collectLogs", "synchronize", "clearError", "usbList", "usbEject", "usbOpen", "systemToggleStatus", "systemToggle"},
	"settings":      {"settings", "settingsFocus", "update", "reloadSettings", "resetMotion", "resetAppearance", "resetSettingsColors", "toggleAutoStart", "hotkeyStatus", "hotkeyUpdate", "hotkeyReset"},
	"extensions":    {"extensionSetEnabled", "reminderPluginConfigure", "hydrationRecord", "aiQuotaConfigure", "aiQuotaRefresh", "aiQuotaSourceAdd", "aiQuotaSourceRemove", "aiQuotaSourceTrigger", "aiSessionConfigure", "aiSessionRefresh", "aiSessionRespond", "aiSessionFocus", "aiSessionInstallHook", "calendarConfigure", "calendarRefresh", "calendarSourceAdd", "calendarSourceRemove", "calendarOpenMeeting", "calendarTestSource", "mailNotify", "pluginCardsRefresh", "pluginInstall", "pluginEnable", "pluginRemove", "pluginActionInvoke"},
	"widgets":       {"widgetAdd", "widgetUpdate", "widgetRemove", "widgetLaunch", "overviewWidgetSet", "overviewWidgetRemove"},
	"productivity":  {"shelfAdd", "shelfRemove", "shelfClear", "shelfOpen", "shelfReveal", "shelfDragOut", "clipboardCapture", "clipboardCopy", "clipboardPin", "clipboardRemove", "clipboardClear", "inboxMarkRead", "inboxMarkAllRead", "inboxRemove", "inboxClear", "inboxAction", "inboxRefresh"},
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

func isPathSepByte(b byte) bool {
	return b == '\\' || b == '/'
}

func isASCIIAlphaByte(b byte) bool {
	return (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z')
}

// ValidateModuleStagePath strictly rejects UNC paths (\\..., //..., \/..., /\...),
// Windows device / NT namespace paths (\\?\, \\.\, \??\), NTFS Alternate Data Streams (:),
// drive-relative paths, relative traversal (. / ..), control characters, and non-.dll files
// before forwarding moduleStage to the native host.
func ValidateModuleStagePath(rawPath string) error {
	if rawPath == "" || len(rawPath) > 2048 {
		return errors.New("moduleStage path is empty or too long")
	}
	for i := 0; i < len(rawPath); i++ {
		if rawPath[i] < 0x20 || rawPath[i] == 0x7f {
			return errors.New("moduleStage path contains control characters")
		}
	}
	if rawPath[0] == ' ' || rawPath[len(rawPath)-1] == ' ' || rawPath[len(rawPath)-1] == '.' {
		return errors.New("moduleStage path has invalid leading/trailing space or dot")
	}
	// Reject UNC and Win32 device / NT object namespace prefixes.
	if len(rawPath) >= 2 && isPathSepByte(rawPath[0]) && isPathSepByte(rawPath[1]) {
		return errors.New("moduleStage path must not use UNC or device path prefix")
	}
	if len(rawPath) >= 4 && isPathSepByte(rawPath[0]) && rawPath[1] == '?' && rawPath[2] == '?' && isPathSepByte(rawPath[3]) {
		return errors.New("moduleStage path must not use NT namespace prefix")
	}
	// Require a Windows drive absolute path (e.g. C:\... or C:/...).
	if len(rawPath) < 4 || !isASCIIAlphaByte(rawPath[0]) || rawPath[1] != ':' || !isPathSepByte(rawPath[2]) {
		return errors.New("moduleStage path must be an absolute local drive path")
	}
	// Reject NTFS ADS (any ':' after drive prefix) and illegal Windows path characters.
	for i := 3; i < len(rawPath); i++ {
		switch rawPath[i] {
		case ':', '<', '>', '"', '|', '?', '*':
			return errors.New("moduleStage path contains NTFS ADS colon or illegal character")
		}
	}
	if isPathSepByte(rawPath[len(rawPath)-1]) {
		return errors.New("moduleStage path must point to a .dll file")
	}
	// Check every path segment for traversal or illegal trailing space/dot.
	rest := rawPath[3:]
	var lastSeg string
	for len(rest) > 0 {
		sep := strings.IndexAny(rest, `\/`)
		var seg string
		if sep < 0 {
			seg = rest
			rest = ""
		} else {
			seg = rest[:sep]
			rest = rest[sep+1:]
		}
		if seg == "" {
			continue
		}
		if seg == "." || seg == ".." {
			return errors.New("moduleStage path must not contain relative traversal segments")
		}
		if seg[len(seg)-1] == ' ' || seg[len(seg)-1] == '.' {
			return errors.New("moduleStage path segment has invalid trailing space or dot")
		}
		lastSeg = seg
	}
	dot := strings.LastIndexByte(lastSeg, '.')
	if dot <= 0 || !strings.EqualFold(lastSeg[dot:], ".dll") {
		return errors.New("moduleStage path must end with a .dll filename")
	}
	return nil
}

func validateCommandPayload(name string, body []byte) error {
	if name != "moduleStage" {
		return nil
	}
	var payload map[string]any
	if err := json.Unmarshal(body, &payload); err != nil || payload == nil {
		return errors.New("moduleStage requires a JSON object")
	}
	rawPath, ok := payload["path"].(string)
	if !ok {
		return errors.New("moduleStage requires a string path")
	}
	return ValidateModuleStagePath(rawPath)
}
