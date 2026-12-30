//go:build !windows

package prefs

import (
	"os"
	"path/filepath"
	"strings"
	"syscall"
)

// IsSymlinkOrReparsePath 检查目标路径是否为符号链接。
func IsSymlinkOrReparsePath(path string) bool {
	return isSymlinkOrReparsePath(path)
}

func isSymlinkOrReparsePath(path string) bool {
	if path == "" {
		return false
	}
	info, err := os.Lstat(path)
	if err == nil && info.Mode()&os.ModeSymlink != 0 {
		return true
	}
	return false
}

func isHardlinkedRegularFile(path string) bool {
	info, err := os.Lstat(path)
	if err != nil || !info.Mode().IsRegular() {
		return false
	}
	if st, ok := info.Sys().(*syscall.Stat_t); ok && st.Nlink > 1 {
		return true
	}
	return false
}

func resolveFinalPathForContainment(path string) (string, error) {
	resolved, err := filepath.EvalSymlinks(path)
	if err != nil {
		return "", err
	}
	abs, err := filepath.Abs(resolved)
	if err != nil {
		return "", err
	}
	return strings.ReplaceAll(filepath.Clean(abs), `\`, "/"), nil
}

func inspectMailboxDpapiMetadata(dataDir string) (exists bool, accounts []MailboxMetadataEntry) {
	if strings.TrimSpace(dataDir) == "" {
		return false, nil
	}
	dpapiPath, ok := safeDataSubpath(dataDir, "mail-account.dpapi")
	if !ok {
		return false, nil
	}
	raw, err := readFileLimited(dpapiPath, 256*1024)
	if err != nil || len(raw) == 0 {
		return false, nil
	}
	return true, nil
}
