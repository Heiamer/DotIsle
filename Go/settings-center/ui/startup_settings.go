package ui

import (
	"dotisle/settings/prefs"
)

// LoadStartupSettings reads the persisted opening switch once, before the first
// frame. It never waits for the pipe; later snapshots override this fallback.
func (a *App) LoadStartupSettings() {
	a.syncMailNotifyPref()
	if a.startupSettingsLoaded {
		return
	}
	a.startupSettingsLoaded = true
	a.startupSignatureEnabled = true
	settings, err := prefs.LoadSettingsMap(a.Data)
	if err != nil || settings == nil {
		return
	}
	if enabled, ok := settings["StartupSignatureEnabled"].(bool); ok {
		a.startupSignatureEnabled = enabled
	}
	a.startupWidgetsOff = settings["WidgetSystemEnabled"] == false
}

func (a *App) signatureEnabled() bool {
	if enabled, ok := a.settings()["StartupSignatureEnabled"].(bool); ok {
		return enabled
	}
	return !a.startupSettingsLoaded || a.startupSignatureEnabled
}
