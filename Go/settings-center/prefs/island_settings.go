// Island settings schemas aligned 1:1 with Cpp/island-core/src/model.cpp and
// Data/settings.json: AI Session Monitor, 6-Source IM Aggregator, ICS/CalDAV
// Calendar Sync, Multi-Monitor Independent Island, Lightweight Plugin Cards,
// File Shelf, Unread Inbox, and couiLight/couiDark widget theme normalization.
package prefs

import (
	"encoding/json"
	"net/url"
	"os"
	"path/filepath"
	"sort"
	"strings"
)

// ---- 1. AI Session Monitor (settings.json -> "AiSessionMonitor") ------------

type AiSessionMonitorSettings struct {
	Enabled                  bool   `json:"enabled"`
	WatchPath                string `json:"watchPath"`
	WatchDirectoryEnabled    bool   `json:"watchDirectoryEnabled"`
	ClaudeCode               bool   `json:"claudeCode"`
	Codex                    bool   `json:"codex"`
	GeminiCli                bool   `json:"geminiCli"`
	NotifyAwaitingApproval   bool   `json:"notifyAwaitingApproval"`
	NotifyCompleted          bool   `json:"notifyCompleted"`
	NotifyFailed             bool   `json:"notifyFailed"`
	AutoHideCompletedSeconds int    `json:"autoHideCompletedSeconds"`
}

func DefaultAiSessionMonitor() AiSessionMonitorSettings {
	return AiSessionMonitorSettings{
		Enabled:                  true,
		WatchPath:                "",
		WatchDirectoryEnabled:    true,
		ClaudeCode:               true,
		Codex:                    true,
		GeminiCli:                true,
		NotifyAwaitingApproval:   true,
		NotifyCompleted:          true,
		NotifyFailed:             true,
		AutoHideCompletedSeconds: 300,
	}
}

func (s *AiSessionMonitorSettings) Clamp() {
	s.WatchPath = strings.TrimSpace(s.WatchPath)
	if len(s.WatchPath) > 512 {
		s.WatchPath = s.WatchPath[:512]
	}
	if s.AutoHideCompletedSeconds < 0 {
		s.AutoHideCompletedSeconds = 0
	}
	if s.AutoHideCompletedSeconds > 3600 {
		s.AutoHideCompletedSeconds = 3600
	}
}

func (s AiSessionMonitorSettings) ToMap() map[string]any {
	s.Clamp()
	return map[string]any{
		"enabled":                  s.Enabled,
		"watchPath":                s.WatchPath,
		"watchDirectoryEnabled":    s.WatchDirectoryEnabled,
		"claudeCode":               s.ClaudeCode,
		"codex":                    s.Codex,
		"geminiCli":                s.GeminiCli,
		"notifyAwaitingApproval":   s.NotifyAwaitingApproval,
		"notifyCompleted":          s.NotifyCompleted,
		"notifyFailed":             s.NotifyFailed,
		"autoHideCompletedSeconds": s.AutoHideCompletedSeconds,
	}
}

func ParseAiSessionMonitor(raw any) AiSessionMonitorSettings {
	out := DefaultAiSessionMonitor()
	m, ok := raw.(map[string]any)
	if !ok {
		return out
	}
	out.Enabled = readMapBool(m, "enabled", out.Enabled)
	out.WatchPath = readMapString(m, "watchPath", out.WatchPath)
	out.WatchDirectoryEnabled = readMapBool(m, "watchDirectoryEnabled", out.WatchDirectoryEnabled)
	out.ClaudeCode = readMapBool(m, "claudeCode", out.ClaudeCode)
	out.Codex = readMapBool(m, "codex", out.Codex)
	out.GeminiCli = readMapBool(m, "geminiCli", out.GeminiCli)
	out.NotifyAwaitingApproval = readMapBool(m, "notifyAwaitingApproval", out.NotifyAwaitingApproval)
	out.NotifyCompleted = readMapBool(m, "notifyCompleted", out.NotifyCompleted)
	out.NotifyFailed = readMapBool(m, "notifyFailed", out.NotifyFailed)
	out.AutoHideCompletedSeconds = readMapInt(m, "autoHideCompletedSeconds", out.AutoHideCompletedSeconds)
	out.Clamp()
	return out
}

// ---- 2. 6-Source IM Aggregator (settings.json -> "ImAggregator") ------------

type ImAggregatorSettings struct {
	Enabled            bool `json:"enabled"`
	Wechat             bool `json:"wechat"`
	QQ                 bool `json:"qq"`
	DingTalkEnabled    bool `json:"dingTalkEnabled"`
	FeishuEnabled      bool `json:"feishuEnabled"`
	Discord            bool `json:"discord"`
	Telegram           bool `json:"telegram"`
	MergeWindowSeconds int  `json:"mergeWindowSeconds"`
	PrivacyMode        bool `json:"privacyMode"`
	UiaBodyCapture     bool `json:"uiaBodyCapture"`
}

func DefaultImAggregator() ImAggregatorSettings {
	return ImAggregatorSettings{
		Enabled:            true,
		Wechat:             true,
		QQ:                 true,
		DingTalkEnabled:    true,
		FeishuEnabled:      true,
		Discord:            true,
		Telegram:           true,
		MergeWindowSeconds: 8,
		PrivacyMode:        false,
		UiaBodyCapture:     true,
	}
}

func (s *ImAggregatorSettings) Clamp() {
	if s.MergeWindowSeconds < 0 {
		s.MergeWindowSeconds = 0
	}
	if s.MergeWindowSeconds > 300 {
		s.MergeWindowSeconds = 300
	}
}

func (s ImAggregatorSettings) ToMap() map[string]any {
	s.Clamp()
	return map[string]any{
		"enabled":            s.Enabled,
		"wechat":             s.Wechat,
		"qq":                 s.QQ,
		"dingTalkEnabled":    s.DingTalkEnabled,
		"feishuEnabled":      s.FeishuEnabled,
		"discord":            s.Discord,
		"telegram":           s.Telegram,
		"mergeWindowSeconds": s.MergeWindowSeconds,
		"privacyMode":        s.PrivacyMode,
		"uiaBodyCapture":     s.UiaBodyCapture,
	}
}

func ParseImAggregator(raw any) ImAggregatorSettings {
	out := DefaultImAggregator()
	m, ok := raw.(map[string]any)
	if !ok {
		return out
	}
	out.Enabled = readMapBool(m, "enabled", out.Enabled)
	out.Wechat = readMapBool(m, "wechat", out.Wechat)
	out.QQ = readMapBool(m, "qq", out.QQ)
	out.DingTalkEnabled = readMapBool(m, "dingTalkEnabled", out.DingTalkEnabled)
	out.FeishuEnabled = readMapBool(m, "feishuEnabled", out.FeishuEnabled)
	out.Discord = readMapBool(m, "discord", out.Discord)
	out.Telegram = readMapBool(m, "telegram", out.Telegram)
	out.MergeWindowSeconds = readMapInt(m, "mergeWindowSeconds", out.MergeWindowSeconds)
	out.PrivacyMode = readMapBool(m, "privacyMode", out.PrivacyMode)
	out.UiaBodyCapture = readMapBool(m, "uiaBodyCapture", out.UiaBodyCapture)
	out.Clamp()
	return out
}

// ---- 3. ICS / CalDAV Calendar Sync (settings.json -> "CalendarSync") --------

type CalendarSource struct {
	ID                     string `json:"id"`
	Name                   string `json:"name"`
	Type                   string `json:"type"` // "IcsUrl" | "LocalIcsFile" | "CalDav"
	URL                    string `json:"url"`
	Enabled                bool   `json:"enabled"`
	ColorHex               string `json:"colorHex"`
	RefreshIntervalMinutes int    `json:"refreshIntervalMinutes"`
	Username               string `json:"username,omitempty"`
	CredentialRef          string `json:"credentialRef,omitempty"`
}

func (s *CalendarSource) Clamp() {
	s.ID = strings.TrimSpace(s.ID)
	s.Name = strings.TrimSpace(s.Name)
	s.URL = strings.TrimSpace(s.URL)
	s.Username = strings.TrimSpace(s.Username)
	s.CredentialRef = strings.TrimSpace(s.CredentialRef)
	switch s.Type {
	case "IcsUrl", "LocalIcsFile", "CalDav":
	default:
		s.Type = "IcsUrl"
	}
	if s.ColorHex == "" || s.ColorHex[0] != '#' || len(s.ColorHex) != 7 {
		s.ColorHex = "#2563EB"
	}
	if s.RefreshIntervalMinutes < 5 {
		s.RefreshIntervalMinutes = 5
	}
	if s.RefreshIntervalMinutes > 1440 {
		s.RefreshIntervalMinutes = 1440
	}
}

func (s CalendarSource) ToMap() map[string]any {
	s.Clamp()
	m := map[string]any{
		"id":                     s.ID,
		"name":                   s.Name,
		"type":                   s.Type,
		"url":                    s.URL,
		"enabled":                s.Enabled,
		"colorHex":               s.ColorHex,
		"refreshIntervalMinutes": s.RefreshIntervalMinutes,
	}
	if s.Username != "" {
		m["username"] = s.Username
	}
	if s.CredentialRef != "" {
		m["credentialRef"] = s.CredentialRef
	}
	return m
}

// ValidateCalendarSourceURL verifies that ICS/CalDAV URLs use https:// or webcal://
// (or a non-empty local path for LocalIcsFile).
func ValidateCalendarSourceURL(srcType, rawURL string) bool {
	trimmed := strings.TrimSpace(rawURL)
	if trimmed == "" {
		return false
	}
	if srcType == "LocalIcsFile" {
		return !strings.Contains(trimmed, "..")
	}
	u, err := url.Parse(trimmed)
	if err != nil || u.Host == "" {
		return false
	}
	scheme := strings.ToLower(u.Scheme)
	return scheme == "https" || scheme == "http" || scheme == "webcal"
}

type CalendarSyncSettings struct {
	Enabled             bool             `json:"enabled"`
	ReminderLeadMinutes int              `json:"reminderLeadMinutes"`
	SyncIntervalMinutes int              `json:"syncIntervalMinutes"`
	TodayOnly           bool             `json:"todayOnly"`
	ShowTodos           bool             `json:"showTodos"`
	OneClickJoinEnabled bool             `json:"oneClickJoinEnabled"`
	Sources             []CalendarSource `json:"sources"`
}

func DefaultCalendarSync() CalendarSyncSettings {
	return CalendarSyncSettings{
		Enabled:             true,
		ReminderLeadMinutes: 10,
		SyncIntervalMinutes: 30,
		TodayOnly:           false,
		ShowTodos:           true,
		OneClickJoinEnabled: true,
		Sources:             []CalendarSource{},
	}
}

func (s *CalendarSyncSettings) Clamp() {
	if s.ReminderLeadMinutes < 1 {
		s.ReminderLeadMinutes = 1
	}
	if s.ReminderLeadMinutes > 120 {
		s.ReminderLeadMinutes = 120
	}
	if s.SyncIntervalMinutes < 5 {
		s.SyncIntervalMinutes = 5
	}
	if s.SyncIntervalMinutes > 1440 {
		s.SyncIntervalMinutes = 1440
	}
	if s.Sources == nil {
		s.Sources = []CalendarSource{}
	}
	for i := range s.Sources {
		s.Sources[i].Clamp()
	}
}

func (s CalendarSyncSettings) ToConfigMap() map[string]any {
	s.Clamp()
	return map[string]any{
		"enabled":             s.Enabled,
		"reminderLeadMinutes": s.ReminderLeadMinutes,
		"syncIntervalMinutes": s.SyncIntervalMinutes,
		"todayOnly":           s.TodayOnly,
		"showTodos":           s.ShowTodos,
		"oneClickJoinEnabled": s.OneClickJoinEnabled,
	}
}

func ParseCalendarSync(raw any) CalendarSyncSettings {
	out := DefaultCalendarSync()
	m, ok := raw.(map[string]any)
	if !ok {
		return out
	}
	out.Enabled = readMapBool(m, "enabled", out.Enabled)
	out.ReminderLeadMinutes = readMapInt(m, "reminderLeadMinutes", out.ReminderLeadMinutes)
	out.SyncIntervalMinutes = readMapInt(m, "syncIntervalMinutes", out.SyncIntervalMinutes)
	out.TodayOnly = readMapBool(m, "todayOnly", out.TodayOnly)
	out.ShowTodos = readMapBool(m, "showTodos", out.ShowTodos)
	out.OneClickJoinEnabled = readMapBool(m, "oneClickJoinEnabled", out.OneClickJoinEnabled)
	if list, ok := m["sources"].([]any); ok {
		for _, item := range list {
			sm, ok := item.(map[string]any)
			if !ok {
				continue
			}
			src := CalendarSource{
				ID:                     readMapString(sm, "id", ""),
				Name:                   readMapString(sm, "name", ""),
				Type:                   readMapString(sm, "type", "IcsUrl"),
				URL:                    readMapString(sm, "url", ""),
				Enabled:                readMapBool(sm, "enabled", true),
				ColorHex:               readMapString(sm, "colorHex", "#2563EB"),
				RefreshIntervalMinutes: readMapInt(sm, "refreshIntervalMinutes", 30),
				Username:               readMapString(sm, "username", ""),
				CredentialRef:          readMapString(sm, "credentialRef", ""),
			}
			src.Clamp()
			out.Sources = append(out.Sources, src)
		}
	}
	out.Clamp()
	return out
}

// ---- 4. Multi-Monitor Independent Island (settings.json -> "multiMonitor") --

type MonitorIslandPolicy struct {
	MonitorID     string   `json:"monitorId"`
	Enabled       bool     `json:"enabled"`
	Anchor        string   `json:"anchor"`     // TopCenter | TopLeft | TopRight | LeftEdge | RightEdge | Taskbar
	OffsetX       int      `json:"offsetX"`    // -2000..2000
	OffsetY       int      `json:"offsetY"`    // -2000..2000
	Visibility    string   `json:"visibility"` // AlwaysShow | HideOnFullscreen | OnlyWhenActive
	SyncMode      string   `json:"syncMode"`   // MirrorPrimary | Independent
	CardWhitelist []string `json:"cardWhitelist"`
}

func DefaultMonitorPolicy(monitorID string) MonitorIslandPolicy {
	return MonitorIslandPolicy{
		MonitorID:     monitorID,
		Enabled:       true,
		Anchor:        "TopCenter",
		OffsetX:       0,
		OffsetY:       0,
		Visibility:    "HideOnFullscreen",
		SyncMode:      "MirrorPrimary",
		CardWhitelist: []string{},
	}
}

func (p *MonitorIslandPolicy) Clamp() {
	p.MonitorID = strings.TrimSpace(p.MonitorID)
	switch p.Anchor {
	case "TopCenter", "TopLeft", "TopRight", "LeftEdge", "RightEdge", "Taskbar":
	default:
		p.Anchor = "TopCenter"
	}
	if p.OffsetX < -2000 {
		p.OffsetX = -2000
	}
	if p.OffsetX > 2000 {
		p.OffsetX = 2000
	}
	if p.OffsetY < -2000 {
		p.OffsetY = -2000
	}
	if p.OffsetY > 2000 {
		p.OffsetY = 2000
	}
	switch p.Visibility {
	case "AlwaysShow", "HideOnFullscreen", "OnlyWhenActive":
	default:
		p.Visibility = "HideOnFullscreen"
	}
	switch p.SyncMode {
	case "MirrorPrimary", "Independent":
	default:
		p.SyncMode = "MirrorPrimary"
	}
	if p.CardWhitelist == nil {
		p.CardWhitelist = []string{}
	}
}

func (p MonitorIslandPolicy) ToMap() map[string]any {
	p.Clamp()
	return map[string]any{
		"monitorId":     p.MonitorID,
		"enabled":       p.Enabled,
		"anchor":        p.Anchor,
		"offsetX":       p.OffsetX,
		"offsetY":       p.OffsetY,
		"visibility":    p.Visibility,
		"syncMode":      p.SyncMode,
		"cardWhitelist": p.CardWhitelist,
	}
}

type MultiMonitorSettings struct {
	Mode     string                `json:"mode"` // PrimaryOnly | FollowCursor | IndependentPerMonitor
	Monitors []MonitorIslandPolicy `json:"monitors"`
}

func DefaultMultiMonitor() MultiMonitorSettings {
	return MultiMonitorSettings{
		Mode:     "PrimaryOnly",
		Monitors: []MonitorIslandPolicy{},
	}
}

func (m *MultiMonitorSettings) Clamp() {
	switch m.Mode {
	case "PrimaryOnly", "FollowCursor", "IndependentPerMonitor":
	default:
		m.Mode = "PrimaryOnly"
	}
	if m.Monitors == nil {
		m.Monitors = []MonitorIslandPolicy{}
	}
	for i := range m.Monitors {
		m.Monitors[i].Clamp()
	}
}

func (m MultiMonitorSettings) ToMap() map[string]any {
	m.Clamp()
	mons := make([]any, 0, len(m.Monitors))
	for _, p := range m.Monitors {
		mons = append(mons, p.ToMap())
	}
	return map[string]any{
		"mode":     m.Mode,
		"monitors": mons,
	}
}

func ParseMultiMonitor(raw any) MultiMonitorSettings {
	out := DefaultMultiMonitor()
	m, ok := raw.(map[string]any)
	if !ok {
		return out
	}
	if cfg, ok := m["config"].(map[string]any); ok {
		m = cfg
	}
	out.Mode = readMapString(m, "mode", out.Mode)
	if list, ok := m["monitors"].([]any); ok {
		for _, item := range list {
			pm, ok := item.(map[string]any)
			if !ok {
				continue
			}
			id := readMapString(pm, "monitorId", "")
			if id == "" {
				continue
			}
			pol := MonitorIslandPolicy{
				MonitorID:     id,
				Enabled:       readMapBool(pm, "enabled", true),
				Anchor:        readMapString(pm, "anchor", "TopCenter"),
				OffsetX:       readMapInt(pm, "offsetX", 0),
				OffsetY:       readMapInt(pm, "offsetY", 0),
				Visibility:    readMapString(pm, "visibility", "HideOnFullscreen"),
				SyncMode:      readMapString(pm, "syncMode", "MirrorPrimary"),
				CardWhitelist: readMapStringSlice(pm, "cardWhitelist"),
			}
			pol.Clamp()
			out.Monitors = append(out.Monitors, pol)
		}
	}
	out.Clamp()
	return out
}

// ---- 5. Lightweight Plugin Cards (settings.json -> "plugins") ---------------

type PluginCardSettings struct {
	EnabledOverrides map[string]bool `json:"enabledOverrides"`
}

func DefaultPluginCardSettings() PluginCardSettings {
	return PluginCardSettings{EnabledOverrides: map[string]bool{}}
}

func (p *PluginCardSettings) IsEnabled(pluginID string, defaultEnabled bool) bool {
	if p != nil && p.EnabledOverrides != nil {
		if v, ok := p.EnabledOverrides[pluginID]; ok {
			return v
		}
	}
	return defaultEnabled
}

func ParsePluginCardSettings(raw any) PluginCardSettings {
	out := DefaultPluginCardSettings()
	m, ok := raw.(map[string]any)
	if !ok {
		return out
	}
	if ov, ok := m["enabledOverrides"].(map[string]any); ok {
		for k, v := range ov {
			if b, ok := v.(bool); ok && k != "" {
				out.EnabledOverrides[k] = b
			}
		}
	}
	return out
}

type LocalPluginManifest struct {
	ID                string   `json:"id"`
	Name              string   `json:"name"`
	Version           string   `json:"version"`
	Author            string   `json:"author"`
	Description       string   `json:"description"`
	Permissions       []string `json:"permissions"`
	EntryType         string   `json:"entryType"`
	RefreshIntervalMs int      `json:"refreshIntervalMs"`
	DefaultEnabled    bool     `json:"defaultEnabled"`
	Enabled           bool     `json:"enabled"`
	Error             string   `json:"error,omitempty"`
}

func isSafePluginDirName(name string) bool {
	if name == "" || name == "." || name == ".." || len(name) > 64 {
		return false
	}
	if strings.ContainsAny(name, `/\`) || strings.Contains(name, "..") {
		return false
	}
	for _, r := range name {
		if !((r >= 'a' && r <= 'z') || (r >= 'A' && r <= 'Z') || (r >= '0' && r <= '9') || r == '-' || r == '_' || r == '.') {
			return false
		}
	}
	return true
}

// DiscoverLocalPlugins scans <dataDir>/plugins/<id>/manifest.json with strict
// path traversal protection, mirroring the native multi-monitor plugin manifest model.
func DiscoverLocalPlugins(dataDir string, settings PluginCardSettings) []LocalPluginManifest {
	if strings.TrimSpace(dataDir) == "" {
		return nil
	}
	root := filepath.Join(dataDir, "plugins")
	entries, err := os.ReadDir(root)
	if err != nil {
		return nil
	}
	out := make([]LocalPluginManifest, 0, len(entries))
	for _, entry := range entries {
		if !entry.IsDir() || !isSafePluginDirName(entry.Name()) {
			continue
		}
		manifestPath := filepath.Join(root, entry.Name(), "manifest.json")
		raw, err := os.ReadFile(manifestPath)
		if err != nil {
			continue
		}
		item := LocalPluginManifest{
			ID:                entry.Name(),
			Name:              entry.Name(),
			EntryType:         "ipc",
			RefreshIntervalMs: 5000,
			DefaultEnabled:    true,
		}
		var doc map[string]any
		if err := json.Unmarshal(raw, &doc); err != nil {
			item.Error = "manifest.json 解析失败"
			item.Enabled = false
			out = append(out, item)
			continue
		}
		if id := readMapString(doc, "id", ""); id != "" && isSafePluginDirName(id) {
			item.ID = id
		}
		if name := readMapString(doc, "name", ""); name != "" {
			item.Name = name
		}
		item.Version = readMapString(doc, "version", "0.1.0")
		item.Author = readMapString(doc, "author", "")
		item.Description = readMapString(doc, "description", "")
		item.Permissions = readMapStringSlice(doc, "permissions")
		item.EntryType = readMapString(doc, "entryType", "ipc")
		item.RefreshIntervalMs = readMapInt(doc, "refreshIntervalMs", 5000)
		item.DefaultEnabled = readMapBool(doc, "defaultEnabled", true)
		item.Enabled = settings.IsEnabled(item.ID, item.DefaultEnabled)
		out = append(out, item)
	}
	sort.Slice(out, func(i, j int) bool { return out[i].ID < out[j].ID })
	return out
}

// ---- 6. File Shelf & Unread Inbox (settings.json -> "FileShelf", "UnreadInbox")

type FileShelfSettings struct {
	Enabled          bool   `json:"enabled"`
	AutoExpandOnDrag bool   `json:"autoExpandOnDrag"`
	Mode             string `json:"mode"` // "copy" | "move"
	MaxItems         int    `json:"maxItems"`
	TtlMinutes       int    `json:"ttlMinutes"`
	ClearOnExit      bool   `json:"clearOnExit"`
	Persist          bool   `json:"persist"`
	ShowPreviewBadge bool   `json:"showPreviewBadge"`
}

func DefaultFileShelf() FileShelfSettings {
	return FileShelfSettings{
		Enabled:          true,
		AutoExpandOnDrag: true,
		Mode:             "copy",
		MaxItems:         20,
		TtlMinutes:       0,
		ClearOnExit:      true,
		Persist:          false,
		ShowPreviewBadge: true,
	}
}

func (s *FileShelfSettings) Clamp() {
	if strings.EqualFold(strings.TrimSpace(s.Mode), "move") {
		s.Mode = "move"
	} else {
		s.Mode = "copy"
	}
	if s.MaxItems < 1 {
		s.MaxItems = 1
	}
	if s.MaxItems > 100 {
		s.MaxItems = 100
	}
	if s.TtlMinutes < 0 {
		s.TtlMinutes = 0
	}
	if s.TtlMinutes > 1440 {
		s.TtlMinutes = 1440
	}
}

func (s FileShelfSettings) ToMap() map[string]any {
	s.Clamp()
	return map[string]any{
		"enabled":          s.Enabled,
		"autoExpandOnDrag": s.AutoExpandOnDrag,
		"mode":             s.Mode,
		"maxItems":         s.MaxItems,
		"ttlMinutes":       s.TtlMinutes,
		"clearOnExit":      s.ClearOnExit,
		"persist":          s.Persist,
		"showPreviewBadge": s.ShowPreviewBadge,
	}
}

func ParseFileShelf(raw any) FileShelfSettings {
	out := DefaultFileShelf()
	m, ok := raw.(map[string]any)
	if !ok {
		return out
	}
	out.Enabled = readMapBool(m, "enabled", out.Enabled)
	out.AutoExpandOnDrag = readMapBool(m, "autoExpandOnDrag", out.AutoExpandOnDrag)
	if _, hasMode := m["mode"]; hasMode {
		out.Mode = readMapString(m, "mode", out.Mode)
	} else {
		out.Mode = readMapString(m, "transferMode", out.Mode)
	}
	out.MaxItems = readMapInt(m, "maxItems", out.MaxItems)
	if _, hasTTL := m["ttlMinutes"]; hasTTL {
		out.TtlMinutes = readMapInt(m, "ttlMinutes", out.TtlMinutes)
	} else {
		out.TtlMinutes = readMapInt(m, "autoExpireMinutes", out.TtlMinutes)
	}
	if v, ok := m["clearOnExit"].(bool); ok {
		out.ClearOnExit = v
		out.Persist = !v
	} else if v, ok := m["persist"].(bool); ok {
		out.Persist = v
		out.ClearOnExit = !v
	}
	out.ShowPreviewBadge = readMapBool(m, "showPreviewBadge", out.ShowPreviewBadge)
	out.Clamp()
	return out
}

type UnreadInboxSettings struct {
	Enabled             bool     `json:"enabled"`
	MaxItems            int      `json:"maxItems"`
	AutoMarkReadOnClick bool     `json:"autoMarkReadOnClick"`
	IncludeIm           bool     `json:"includeIm"`
	IncludeSystem       bool     `json:"includeSystem"`
	IncludeMail         bool     `json:"includeMail"`
	IncludePlugin       bool     `json:"includePlugin"`
	CollectDuringDnd    bool     `json:"collectDuringDnd"`
	MutedSources        []string `json:"mutedSources"`
}

func DefaultUnreadInbox() UnreadInboxSettings {
	return UnreadInboxSettings{
		Enabled:             true,
		MaxItems:            100,
		AutoMarkReadOnClick: true,
		IncludeIm:           true,
		IncludeSystem:       true,
		IncludeMail:         true,
		IncludePlugin:       true,
		CollectDuringDnd:    true,
		MutedSources:        []string{},
	}
}

func (s *UnreadInboxSettings) Clamp() {
	if s.MaxItems < 10 {
		s.MaxItems = 10
	}
	if s.MaxItems > 500 {
		s.MaxItems = 500
	}
	if s.MutedSources == nil {
		s.MutedSources = []string{}
	}
}

func (s UnreadInboxSettings) ToMap() map[string]any {
	s.Clamp()
	return map[string]any{
		"enabled":             s.Enabled,
		"maxItems":            s.MaxItems,
		"autoMarkReadOnClick": s.AutoMarkReadOnClick,
		"includeIm":           s.IncludeIm,
		"includeSystem":       s.IncludeSystem,
		"includeMail":         s.IncludeMail,
		"includePlugin":       s.IncludePlugin,
		"collectDuringDnd":    s.CollectDuringDnd,
		"mutedSources":        s.MutedSources,
	}
}

func ParseUnreadInbox(raw any) UnreadInboxSettings {
	out := DefaultUnreadInbox()
	m, ok := raw.(map[string]any)
	if !ok {
		return out
	}
	out.Enabled = readMapBool(m, "enabled", out.Enabled)
	out.MaxItems = readMapInt(m, "maxItems", out.MaxItems)
	out.AutoMarkReadOnClick = readMapBool(m, "autoMarkReadOnClick", out.AutoMarkReadOnClick)
	out.IncludeIm = readMapBool(m, "includeIm", out.IncludeIm)
	out.IncludeSystem = readMapBool(m, "includeSystem", out.IncludeSystem)
	out.IncludeMail = readMapBool(m, "includeMail", out.IncludeMail)
	out.IncludePlugin = readMapBool(m, "includePlugin", out.IncludePlugin)
	out.CollectDuringDnd = readMapBool(m, "collectDuringDnd", out.CollectDuringDnd)
	out.MutedSources = readMapStringSlice(m, "mutedSources")
	out.Clamp()
	return out
}

// ---- 7. Desktop Widget Material Normalization (couiLight / couiDark) --------

// NormalizeWidgetMaterial normalizes widget material keys to one of the four
// supported themes ("solidDark", "solidLight", "couiLight", "couiDark"),
// mapping legacy "m3eLight" -> "couiLight" and "m3eDark" -> "couiDark".
func NormalizeWidgetMaterial(key string, dark bool) string {
	switch key {
	case "solidDark", "solidLight", "couiLight", "couiDark":
		return key
	case "m3eLight":
		return "couiLight"
	case "m3eDark":
		return "couiDark"
	}
	if dark {
		return "solidDark"
	}
	return "solidLight"
}

func migrateLegacyMaterialValue(raw any) (string, bool) {
	s, ok := raw.(string)
	if !ok {
		return "", false
	}
	switch s {
	case "m3eLight":
		return "couiLight", true
	case "m3eDark":
		return "couiDark", true
	default:
		return s, false
	}
}

// MigrateLegacySettingsMap performs an in-place migration of legacy
// m3eLight/m3eDark widget material keys on a decoded settings.json root map,
// returning true if any field was updated.
func MigrateLegacySettingsMap(root map[string]any) bool {
	if root == nil {
		return false
	}
	migrated := false
	for _, key := range []string{"DesktopWidgetMaterial", "WidgetMaterial"} {
		if next, ok := migrateLegacyMaterialValue(root[key]); ok {
			root[key] = next
			migrated = true
		}
	}
	for _, listKey := range []string{"DesktopWidgets", "OverviewWidgets"} {
		if items, ok := root[listKey].([]any); ok {
			for _, item := range items {
				m, ok := item.(map[string]any)
				if !ok {
					continue
				}
				for _, field := range []string{"material", "Material"} {
					if next, changed := migrateLegacyMaterialValue(m[field]); changed {
						m[field] = next
						migrated = true
					}
				}
			}
		}
	}
	return migrated
}

// MigrateLegacySettingsFile performs an in-place, lossless migration of legacy
// m3eLight/m3eDark widget material keys in <dataDir>/settings.json to
// couiLight/couiDark. Missing files are a no-op (migrated=false, err=nil);
// corrupted JSON files are left untouched and return an error so startup can
// safely fall back to defaults without crashing.
func MigrateLegacySettingsFile(dataDir string) (bool, error) {
	settingsPath := filepath.Join(dataDir, "settings.json")
	raw, err := os.ReadFile(settingsPath)
	if os.IsNotExist(err) {
		return false, nil
	}
	if err != nil {
		return false, err
	}
	if len(raw) > 2*1024*1024 {
		return false, ErrPrefs("settings.json 超过大小上限，原文件已保留")
	}
	var root map[string]any
	if err := json.Unmarshal(StripUTF8BOM(raw), &root); err != nil {
		return false, err
	}
	if root == nil {
		return false, ErrPrefs("settings.json 不是合法的 JSON 对象，原文件已保留")
	}
	if !MigrateLegacySettingsMap(root) {
		return false, nil
	}
	if err := atomicSave(settingsPath, root); err != nil {
		return false, err
	}
	return true, nil
}

// ReadLanguageSetting reads the persisted "Language" field from
// <dataDir>/settings.json, returning ("", false) if missing, oversized, or invalid.
func ReadLanguageSetting(dataDir string) (string, bool) {
	if strings.TrimSpace(dataDir) == "" {
		return "", false
	}
	settingsPath := filepath.Join(dataDir, "settings.json")
	raw, err := os.ReadFile(settingsPath)
	if err != nil || len(raw) > 2*1024*1024 {
		return "", false
	}
	var root map[string]any
	if err := json.Unmarshal(StripUTF8BOM(raw), &root); err != nil || root == nil {
		return "", false
	}
	lang, ok := root["Language"].(string)
	if !ok || strings.TrimSpace(lang) == "" {
		return "", false
	}
	return strings.TrimSpace(lang), true
}

// SaveLanguageSetting atomically updates "Language" in <dataDir>/settings.json
// when LyricIsland.exe is offline. Missing files are initialized from
// DefaultIslandSettingsMap(); corrupted or oversized files are left untouched
// and return an error.
func SaveLanguageSetting(dataDir, lang string) error {
	if strings.TrimSpace(dataDir) == "" {
		return ErrPrefs("数据目录为空，无法写入语言设置")
	}
	settingsPath := filepath.Join(dataDir, "settings.json")
	raw, err := os.ReadFile(settingsPath)
	var root map[string]any
	switch {
	case os.IsNotExist(err):
		root = DefaultIslandSettingsMap()
	case err != nil:
		return err
	default:
		if len(raw) > 2*1024*1024 {
			return ErrPrefs("settings.json 超过大小上限，原文件已保留")
		}
		if err := json.Unmarshal(StripUTF8BOM(raw), &root); err != nil {
			return err
		}
		if root == nil {
			return ErrPrefs("settings.json 不是合法的 JSON 对象，原文件已保留")
		}
	}
	root["Language"] = strings.TrimSpace(lang)
	return atomicSave(settingsPath, root)
}

// ---- internal map helpers ---------------------------------------------------

func readMapBool(m map[string]any, key string, def bool) bool {
	if v, ok := m[key].(bool); ok {
		return v
	}
	return def
}

func readMapString(m map[string]any, key, def string) string {
	if v, ok := m[key].(string); ok {
		return v
	}
	return def
}

func readMapInt(m map[string]any, key string, def int) int {
	switch v := m[key].(type) {
	case float64:
		return int(v)
	case int:
		return v
	case int64:
		return int(v)
	}
	return def
}

func readMapStringSlice(m map[string]any, key string) []string {
	raw, ok := m[key].([]any)
	if !ok {
		return []string{}
	}
	out := make([]string, 0, len(raw))
	for _, item := range raw {
		if s, ok := item.(string); ok && strings.TrimSpace(s) != "" {
			out = append(out, strings.TrimSpace(s))
		}
	}
	return out
}
