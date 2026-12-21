package prefs

import (
	"bytes"
	"encoding/json"
	"os"
)

// ProductivitySettings mirrors the exact PascalCase settings.json keys owned by
// C++ island-core for File Shelf, Clipboard History, and Notification Inbox.
type ProductivitySettings struct {
	FileShelfEnabled          bool `json:"FileShelfEnabled"`
	FileShelfMaxItems         int  `json:"FileShelfMaxItems"`
	ClipboardHistoryEnabled   bool `json:"ClipboardHistoryEnabled"`
	ClipboardMaxItems         int  `json:"ClipboardMaxItems"`
	ClipboardMaxItemBytes     int  `json:"ClipboardMaxItemBytes"`
	ClipboardExcludeSensitive bool `json:"ClipboardExcludeSensitive"`
	NotificationInboxEnabled  bool `json:"NotificationInboxEnabled"`
	NotificationInboxMaxItems int  `json:"NotificationInboxMaxItems"`
}

const (
	FileShelfMinItems         = 5
	FileShelfMaxItemsLimit    = 100
	FileShelfDefaultMaxItems  = 24
	ClipboardMinItems         = 5
	ClipboardMaxItemsLimit    = 200
	ClipboardDefaultMaxItems  = 50
	ClipboardMinItemBytes     = 1024
	ClipboardMaxItemBytesLim  = 262144
	ClipboardDefaultItemBytes = 65536
	InboxMinItems             = 10
	InboxMaxItemsLimit        = 200
	InboxDefaultMaxItems      = 80
)

func DefaultProductivitySettings() ProductivitySettings {
	return ProductivitySettings{
		FileShelfEnabled:          true,
		FileShelfMaxItems:         FileShelfDefaultMaxItems,
		ClipboardHistoryEnabled:   true,
		ClipboardMaxItems:         ClipboardDefaultMaxItems,
		ClipboardMaxItemBytes:     ClipboardDefaultItemBytes,
		ClipboardExcludeSensitive: true,
		NotificationInboxEnabled:  true,
		NotificationInboxMaxItems: InboxDefaultMaxItems,
	}
}

func clampInt(v, lo, hi int) int {
	if v < lo {
		return lo
	}
	if v > hi {
		return hi
	}
	return v
}

// Normalize clamps every numeric bound to match C++ island-core validation rules.
func (s ProductivitySettings) Normalize() ProductivitySettings {
	s.FileShelfMaxItems = clampInt(s.FileShelfMaxItems, FileShelfMinItems, FileShelfMaxItemsLimit)
	s.ClipboardMaxItems = clampInt(s.ClipboardMaxItems, ClipboardMinItems, ClipboardMaxItemsLimit)
	s.ClipboardMaxItemBytes = clampInt(s.ClipboardMaxItemBytes, ClipboardMinItemBytes, ClipboardMaxItemBytesLim)
	s.NotificationInboxMaxItems = clampInt(s.NotificationInboxMaxItems, InboxMinItems, InboxMaxItemsLimit)
	return s
}

// StripUTF8BOM removes a leading UTF-8 BOM if present without mutating the source slice.
func StripUTF8BOM(raw []byte) []byte {
	return bytes.TrimPrefix(raw, []byte{0xEF, 0xBB, 0xBF})
}

// ParseProductivitySettings decodes PR 4 settings from a raw settings.json byte slice,
// handling UTF-8 BOM, missing keys (upgrade from older settings.json), and bounds clamping.
// Corrupted JSON returns defaults plus an explicit error so callers never overwrite the file.
func ParseProductivitySettings(raw []byte) (ProductivitySettings, error) {
	clean := StripUTF8BOM(raw)
	if len(bytes.TrimSpace(clean)) == 0 {
		return DefaultProductivitySettings(), ErrPrefs("settings.json 为空，原文件已保留")
	}
	var probe map[string]json.RawMessage
	if err := json.Unmarshal(clean, &probe); err != nil {
		return DefaultProductivitySettings(), ErrPrefs("settings.json 读取失败，原文件已保留：" + err.Error())
	}
	out := DefaultProductivitySettings()
	if err := json.Unmarshal(clean, &out); err != nil {
		// Field-level fallback: decode valid fields individually without failing on a single mistyped field.
		if v, ok := probe["FileShelfEnabled"]; ok {
			_ = json.Unmarshal(v, &out.FileShelfEnabled)
		}
		if v, ok := probe["FileShelfMaxItems"]; ok {
			_ = json.Unmarshal(v, &out.FileShelfMaxItems)
		}
		if v, ok := probe["ClipboardHistoryEnabled"]; ok {
			_ = json.Unmarshal(v, &out.ClipboardHistoryEnabled)
		}
		if v, ok := probe["ClipboardMaxItems"]; ok {
			_ = json.Unmarshal(v, &out.ClipboardMaxItems)
		}
		if v, ok := probe["ClipboardMaxItemBytes"]; ok {
			_ = json.Unmarshal(v, &out.ClipboardMaxItemBytes)
		}
		if v, ok := probe["ClipboardExcludeSensitive"]; ok {
			_ = json.Unmarshal(v, &out.ClipboardExcludeSensitive)
		}
		if v, ok := probe["NotificationInboxEnabled"]; ok {
			_ = json.Unmarshal(v, &out.NotificationInboxEnabled)
		}
		if v, ok := probe["NotificationInboxMaxItems"]; ok {
			_ = json.Unmarshal(v, &out.NotificationInboxMaxItems)
		}
	}
	return out.Normalize(), nil
}

// LoadProductivitySettings reads settings.json from disk safely.
// Missing file returns defaults with nil error; corrupted JSON returns defaults with an error
// and preserves the original bytes untouched on disk.
func LoadProductivitySettings(path string) (ProductivitySettings, error) {
	raw, err := os.ReadFile(path)
	if os.IsNotExist(err) {
		return DefaultProductivitySettings(), nil
	}
	if err != nil {
		return DefaultProductivitySettings(), err
	}
	if len(raw) > 16*1024*1024 {
		return DefaultProductivitySettings(), ErrPrefs("settings.json 文件过大，原文件已保留")
	}
	return ParseProductivitySettings(raw)
}
