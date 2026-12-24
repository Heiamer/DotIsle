package prefs

import (
	"encoding/json"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
)

var (
	corruptGuardMu sync.RWMutex
	corruptGuards  = map[string]string{}
)

func normalizeGuardPath(path string) string {
	if path == "" {
		return ""
	}
	cleaned := filepath.Clean(path)
	if abs, err := filepath.Abs(cleaned); err == nil {
		cleaned = abs
	}
	if runtime.GOOS == "windows" {
		cleaned = strings.ToLower(cleaned)
	}
	return cleaned
}

// UnmarshalJSONObject strips UTF-8 BOM, rejects literal null or non-object JSON
// roots, and unmarshals the JSON object into dst (when dst != nil).
func UnmarshalJSONObject(raw []byte, dst any) (map[string]json.RawMessage, error) {
	cleaned := StripUTF8BOM(raw)
	var root map[string]json.RawMessage
	if err := json.Unmarshal(cleaned, &root); err != nil {
		return nil, err
	}
	if root == nil {
		return nil, ErrPrefs("配置根对象为空（null），原文件已保留")
	}
	if dst != nil {
		if err := json.Unmarshal(cleaned, dst); err != nil {
			return nil, err
		}
	}
	return root, nil
}

// MarkCorrupt records a read-only protection guard for a config file path so
// subsequent Save* calls refuse to overwrite the original bytes on disk.
func MarkCorrupt(path, reason string) {
	key := normalizeGuardPath(path)
	if key == "" {
		return
	}
	if reason == "" {
		reason = "配置文件读取失败，原文件已保留"
	}
	corruptGuardMu.Lock()
	corruptGuards[key] = reason
	corruptGuardMu.Unlock()
}

// ClearCorrupt removes the read-only guard for path after a valid load or when
// the file does not exist. Never call this from Save*.
func ClearCorrupt(path string) {
	key := normalizeGuardPath(path)
	if key == "" {
		return
	}
	corruptGuardMu.Lock()
	delete(corruptGuards, key)
	corruptGuardMu.Unlock()
}

// CorruptReason reports whether path is currently guarded read-only and why.
func CorruptReason(path string) (string, bool) {
	key := normalizeGuardPath(path)
	if key == "" {
		return "", false
	}
	corruptGuardMu.RLock()
	reason, ok := corruptGuards[key]
	corruptGuardMu.RUnlock()
	return reason, ok
}

// IsCorrupt reports whether path is currently marked read-only due to load failure.
func IsCorrupt(path string) bool {
	_, ok := CorruptReason(path)
	return ok
}

// CheckWritable returns an error without touching disk if path is marked corrupt.
func CheckWritable(path string) error {
	if reason, ok := CorruptReason(path); ok {
		return ErrPrefs(reason)
	}
	return nil
}
