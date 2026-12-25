package prefs

import (
	"bytes"
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
	"time"
	"unicode/utf8"
)

// CorruptState retains diagnostic metadata for a config file that failed to load.
type CorruptState struct {
	Path       string    `json:"path"`
	Reason     string    `json:"reason"`
	DetectedAt time.Time `json:"detectedAt"`
	BackupPath string    `json:"backupPath,omitempty"`
}

var (
	corruptGuardMu sync.RWMutex
	corruptGuards  = map[string]CorruptState{}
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

// UnmarshalJSONObject strips UTF-8 BOM, rejects invalid UTF-8 bytes and literal
// null or non-object JSON roots, and unmarshals the JSON object into dst (when dst != nil).
func UnmarshalJSONObject(raw []byte, dst any) (map[string]json.RawMessage, error) {
	cleaned := StripUTF8BOM(raw)
	if !utf8.Valid(cleaned) {
		return nil, ErrPrefs("配置文件包含非法 UTF-8 字节，原文件已保留")
	}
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
	prev := corruptGuards[key]
	detectedAt := prev.DetectedAt
	if detectedAt.IsZero() {
		detectedAt = time.Now().UTC()
	}
	corruptGuards[key] = CorruptState{
		Path:       filepath.Clean(path),
		Reason:     reason,
		DetectedAt: detectedAt,
		BackupPath: prev.BackupPath,
	}
	corruptGuardMu.Unlock()
}

// ClearCorrupt removes the read-only guard for path after a valid load or when
// the file does not exist. Never call this from unconfirmed Save*.
func ClearCorrupt(path string) {
	key := normalizeGuardPath(path)
	if key == "" {
		return
	}
	corruptGuardMu.Lock()
	delete(corruptGuards, key)
	corruptGuardMu.Unlock()
}

// GetCorruptState returns the full retained corrupt state for path if guarded.
func GetCorruptState(path string) (CorruptState, bool) {
	key := normalizeGuardPath(path)
	if key == "" {
		return CorruptState{}, false
	}
	corruptGuardMu.RLock()
	st, ok := corruptGuards[key]
	corruptGuardMu.RUnlock()
	return st, ok
}

// CorruptReason reports whether path is currently guarded read-only and why.
func CorruptReason(path string) (string, bool) {
	st, ok := GetCorruptState(path)
	return st.Reason, ok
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

// BackupCorruptFile creates a timestamped atomic backup (<path>.corrupt.<ts>.bak)
// of a corrupted configuration file, verifying the backup bytes match before returning.
func BackupCorruptFile(path string, now time.Time) (string, error) {
	raw, err := os.ReadFile(path)
	if err != nil {
		return "", err
	}
	if now.IsZero() {
		now = time.Now().UTC()
	} else {
		now = now.UTC()
	}
	dir := filepath.Dir(path)
	base := filepath.Base(path)
	ts := now.Format("20060102-150405.000")

	var target string
	for attempt := 0; attempt < 100; attempt++ {
		name := fmt.Sprintf("%s.corrupt.%s.bak", base, ts)
		if attempt > 0 {
			name = fmt.Sprintf("%s.corrupt.%s-%d.bak", base, ts, attempt)
		}
		candidate := filepath.Join(dir, name)
		if _, statErr := os.Stat(candidate); os.IsNotExist(statErr) {
			target = candidate
			break
		}
	}
	if target == "" {
		return "", ErrPrefs("无法生成唯一的损坏配置备份文件名")
	}

	tmp, err := os.CreateTemp(dir, ".corrupt-bak-*.tmp")
	if err != nil {
		return "", err
	}
	tmpPath := tmp.Name()
	defer os.Remove(tmpPath)
	if _, err := tmp.Write(raw); err != nil {
		_ = tmp.Close()
		return "", err
	}
	if err := tmp.Sync(); err != nil {
		_ = tmp.Close()
		return "", err
	}
	if err := tmp.Close(); err != nil {
		return "", err
	}
	if err := os.Rename(tmpPath, target); err != nil {
		return "", err
	}
	verified, err := os.ReadFile(target)
	if err != nil || !bytes.Equal(verified, raw) {
		return "", ErrPrefs("损坏配置备份校验失败，已中止覆盖")
	}

	key := normalizeGuardPath(path)
	corruptGuardMu.Lock()
	if st, ok := corruptGuards[key]; ok {
		st.BackupPath = target
		corruptGuards[key] = st
	}
	corruptGuardMu.Unlock()
	return target, nil
}
