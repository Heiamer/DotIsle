package ui

import (
	"encoding/json"
	"io"
	"os"
	"path/filepath"

	"dotisle/settings/i18n"
	"dotisle/settings/prefs"
)

// LoadStartupSettings reads the persisted opening switch once, before the first
// frame. It never waits for the pipe; later snapshots override this fallback.
func (a *App) LoadStartupSettings() {
	if a.startupSettingsLoaded {
		return
	}
	a.startupSettingsLoaded = true
	a.startupSignatureEnabled = true
	file, err := os.Open(filepath.Join(a.Data, "settings.json"))
	if err != nil {
		return
	}
	defer file.Close()
	raw, err := io.ReadAll(io.LimitReader(file, 1024*1024+1))
	if err != nil || len(raw) > 1024*1024 {
		return
	}
	var settings map[string]any
	if json.Unmarshal(prefs.StripUTF8BOM(raw), &settings) != nil {
		return
	}
	if enabled, ok := settings["StartupSignatureEnabled"].(bool); ok {
		a.startupSignatureEnabled = enabled
	}
	a.startupWidgetsOff = settings["WidgetSystemEnabled"] == false
	if lang, ok := settings["Language"].(string); ok && lang != "" {
		norm := i18n.NormalizeLanguageSetting(lang)
		if a.Prefs.Language != norm {
			a.Prefs.Language = norm
		}
		i18n.SetLanguage(norm)
	}
}

func (a *App) signatureEnabled() bool {
	if enabled, ok := a.settings()["StartupSignatureEnabled"].(bool); ok {
		return enabled
	}
	return !a.startupSettingsLoaded || a.startupSignatureEnabled
}
