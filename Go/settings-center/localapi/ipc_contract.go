package localapi

import "strings"

// HistoryOpenPayload builds the structured v1 Named Pipe IPC object expected by
// C++ Model::dispatch("historyOpen"), trimming surrounding whitespace and
// omitting blank fields so empty/whitespace-only identifiers are never sent.
func HistoryOpenPayload(id, sourceID string) map[string]any {
	payload := map[string]any{}
	if trimmedID := strings.TrimSpace(id); trimmedID != "" {
		payload["id"] = trimmedID
	}
	if trimmedSource := strings.TrimSpace(sourceID); trimmedSource != "" {
		payload["sourceId"] = trimmedSource
	}
	return payload
}

// ExportConfigBackupPayload builds the structured v1 IPC payload for
// `exportConfigBackup`, keeping `includeClipboardImages` aligned with `includeClipboard`.
func ExportConfigBackupPayload(destPath string, includeClipboard bool) map[string]any {
	return map[string]any{
		"path":                   strings.TrimSpace(destPath),
		"includeClipboard":       includeClipboard,
		"includeClipboardImages": includeClipboard,
	}
}

// IsPublicCommand reports whether a command name is exposed in the localapi
// allowlist (used by cross-process IPC contract tests).
func IsPublicCommand(name string) bool {
	return publicCommands[name]
}
