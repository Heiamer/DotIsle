// Package prefs reads and writes the settings process's local JSON stores with the
// same schemas and defaults as dotisle-domain (preferences schema 3, todos, timers).
package prefs

import (
	"encoding/json"
	"math"
	"os"
	"path/filepath"
	"time"
)

type Background struct {
	Path       string  `json:"path"`
	Enabled    bool    `json:"enabled"`
	Opacity    float64 `json:"opacity"`
	Brightness float64 `json:"brightness"`
	Blur       float64 `json:"blur"`
	Mode       string  `json:"mode"`
}

func defaultBackground() Background {
	return Background{Opacity: 0.3, Brightness: 1, Mode: "Cover"}
}

// Preferences mirrors dotisle_domain::preferences::Preferences (camelCase, schema 3).
type Preferences struct {
	Backgrounds        []Background `json:"backgrounds"`
	Schema             uint32       `json:"schema"`
	Dark               bool         `json:"dark"`
	ThemeMode          string       `json:"themeMode,omitempty"`
	Monet              bool         `json:"monet"`
	Seed               uint32       `json:"seed"`
	Translation        bool         `json:"translation"`
	WordHighlight      bool         `json:"wordHighlight"`
	Online             bool         `json:"online"`
	IncludeBrowser     bool         `json:"includeBrowser"`
	OffsetMs           int          `json:"offsetMs"`
	ReducedMotion      bool         `json:"reducedMotion"`
	Island             bool         `json:"island"`
	AlwaysOnTop        bool         `json:"alwaysOnTop"`
	ReminderSound      bool         `json:"reminderSound"`
	LocalFolders       []string     `json:"localFolders"`
	ControlCenterTheme string       `json:"controlCenterTheme"`
	FontScope          string       `json:"fontScope"`
}

func Default() Preferences {
	return Preferences{
		Backgrounds:        []Background{defaultBackground(), defaultBackground(), defaultBackground(), defaultBackground(), defaultBackground(), defaultBackground()},
		Schema:             3,
		Monet:              true,
		Seed:               0x496b55,
		Translation:        true,
		WordHighlight:      true,
		Online:             true,
		AlwaysOnTop:        true,
		ReminderSound:      true,
		ControlCenterTheme: "Original",
		FontScope:          "Both",
	}
}

// Clone returns a deep copy of Preferences so in-place mutations to Backgrounds or
// LocalFolders cannot corrupt rollback snapshots, while preserving nil vs empty slices.
func (p Preferences) Clone() Preferences {
	out := p
	if p.Backgrounds != nil {
		out.Backgrounds = make([]Background, len(p.Backgrounds))
		copy(out.Backgrounds, p.Backgrounds)
	}
	if p.LocalFolders != nil {
		out.LocalFolders = make([]string, len(p.LocalFolders))
		copy(out.LocalFolders, p.LocalFolders)
	}
	return out
}

var knownPrefKeys = map[string]bool{
	"backgrounds":        true,
	"dark":               true,
	"themeMode":          true,
	"monet":              true,
	"seed":               true,
	"translation":        true,
	"wordHighlight":      true,
	"online":             true,
	"includeBrowser":     true,
	"offsetMs":           true,
	"reducedMotion":      true,
	"island":             true,
	"alwaysOnTop":        true,
	"reminderSound":      true,
	"localFolders":       true,
	"controlCenterTheme": true,
	"fontScope":          true,
}

func hasValidPreferenceField(root map[string]json.RawMessage) bool {
	for k := range root {
		if knownPrefKeys[k] {
			return true
		}
	}
	return false
}

// LoadWithRecovery runs startup transaction recovery before loading preferences,
// returning both the recovery result and any recovery/load error so the UI can
// surface recovery notices or preserve-on-failure warnings.
func LoadWithRecovery(path string) (Preferences, MigrationRecoveryResult, error) {
	var rec MigrationRecoveryResult
	var recErr error
	if dir := filepath.Dir(path); dir != "" && dir != "." {
		rec, recErr = RecoverPendingBackupTransaction(dir)
	}
	p := Default()
	raw, err := os.ReadFile(path)
	if os.IsNotExist(err) {
		ClearCorrupt(path)
		if dir := filepath.Dir(path); dir != "" && dir != "." {
			if _, statErr := os.Stat(filepath.Join(dir, "settings.json")); statErr == nil {
				if settings, loadErr := LoadSettingsMap(dir); loadErr == nil {
					p = SyncSettingsToPreferences(settings, p)
				}
			}
		}
		return p, rec, recErr
	}
	if err != nil {
		MarkCorrupt(path, "偏好读取失败，原文件已保留："+err.Error())
		if recErr != nil {
			return p, rec, ErrPrefs(recErr.Error() + "；" + err.Error())
		}
		return p, rec, err
	}
	if len(raw) > 1024*1024 {
		reason := "偏好文件过大，原文件已保留"
		MarkCorrupt(path, reason)
		return p, rec, ErrPrefs(reason)
	}
	// Reset Schema to 0 before unmarshal so missing schema in legacy files is detected accurately.
	p.Schema = 0
	root, err := UnmarshalJSONObject(raw, &p)
	if err != nil {
		reason := "偏好读取失败，原文件已保留：" + err.Error()
		MarkCorrupt(path, reason)
		return Default(), rec, ErrPrefs(reason)
	}
	switch {
	case p.Schema == 3:
		// Current schema.
	case p.Schema == 1 || p.Schema == 2:
		// Lossless migration from legacy schema 1/2 to schema 3.
		p.Schema = 3
	case p.Schema == 0 && hasValidPreferenceField(root):
		// Lossless migration from pre-schema (schema 0) file containing valid fields.
		p.Schema = 3
	default:
		reason := "不支持此偏好版本，原文件已保留"
		MarkCorrupt(path, reason)
		return Default(), rec, ErrPrefs(reason)
	}
	for len(p.Backgrounds) < 6 {
		p.Backgrounds = append(p.Backgrounds, defaultBackground())
	}
	p.Backgrounds = p.Backgrounds[:6]
	for i := range p.Backgrounds {
		b := &p.Backgrounds[i]
		b.Opacity = clamp(finite(b.Opacity, 0.3), 0, 1)
		b.Brightness = clamp(finite(b.Brightness, 1), 0, 2)
		b.Blur = clamp(finite(b.Blur, 0), 0, 40)
		if b.Mode != "Contain" {
			b.Mode = "Cover"
		}
	}
	switch p.ControlCenterTheme {
	case "Nocturne", "Nothing":
		p.ControlCenterTheme = "Original"
	case "Swiss":
		p.ControlCenterTheme = "Gallery"
	case "Porcelain":
		p.ControlCenterTheme = "Miuix"
	}
	if p.OffsetMs < -10000 {
		p.OffsetMs = -10000
	}
	if p.OffsetMs > 10000 {
		p.OffsetMs = 10000
	}
	p.Seed &= 0xffffff
	ClearCorrupt(path)
	if dir := filepath.Dir(path); dir != "" && dir != "." {
		if _, statErr := os.Stat(filepath.Join(dir, "settings.json")); statErr == nil {
			if settings, err := LoadSettingsMap(dir); err == nil {
				p = SyncSettingsToPreferences(settings, p)
			}
		}
	}
	return p, rec, recErr
}

// Load mirrors Preferences::load, including the repair and migration rules.
func Load(path string) (Preferences, error) {
	p, _, err := LoadWithRecovery(path)
	return p, err
}

// Save writes atomically: temp file + rename, like lyric-backend storage::atomic_write.
// Refuses to overwrite a file marked corrupt until explicitly confirmed via SaveConfirmedOverwrite.
func Save(path string, p *Preferences) error {
	return atomicSave(path, p)
}

// SaveConfirmedOverwrite backs up a corrupt preferences.json to <path>.corrupt.<ts>.bak
// before atomically writing the new preferences. If backup fails, the original file is untouched.
func SaveConfirmedOverwrite(path string, p *Preferences) (string, error) {
	var backupPath string
	if IsCorrupt(path) {
		var err error
		backupPath, err = BackupCorruptFile(path, time.Now())
		if err != nil {
			return "", ErrPrefs("备份损坏配置文件失败，已拒绝覆盖：" + err.Error())
		}
	}
	if err := atomicSaveUnchecked(path, p); err != nil {
		return backupPath, err
	}
	ClearCorrupt(path)
	return backupPath, nil
}

func atomicSave(path string, value any) error {
	if err := CheckWritable(path); err != nil {
		return err
	}
	return atomicSaveUnchecked(path, value)
}

func atomicSaveUnchecked(path string, value any) error {
	raw, err := json.MarshalIndent(value, "", "  ")
	if err != nil {
		return err
	}
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		return err
	}
	f, err := os.CreateTemp(filepath.Dir(path), ".preferences-*.tmp")
	if err != nil {
		return err
	}
	tmp := f.Name()
	defer os.Remove(tmp)
	if _, err = f.Write(raw); err != nil {
		f.Close()
		return err
	}
	if err = f.Sync(); err != nil {
		f.Close()
		return err
	}
	if err = f.Close(); err != nil {
		return err
	}
	return os.Rename(tmp, path)
}

type ErrPrefs string

func (e ErrPrefs) Error() string { return string(e) }

func finite(v, def float64) float64 {
	if !math.IsInf(v, 0) && !math.IsNaN(v) {
		return v
	}
	return def
}

func clamp(v, lo, hi float64) float64 {
	if v < lo {
		return lo
	}
	if v > hi {
		return hi
	}
	return v
}

// Paths returns the store paths inside the island data directory.
func Paths(data string) (prefs, todos, timers string) {
	return filepath.Join(data, "preferences.json"),
		filepath.Join(data, "todos.json"),
		filepath.Join(data, "timers.json")
}
