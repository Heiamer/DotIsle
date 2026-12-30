//go:build !windows

package widgetstudio

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"syscall"

	"dotisle/settings/prefs"
)

func protectAPIKey(apiKey string) (string, error) {
	if apiKey == "" {
		return "", nil
	}
	return "", errors.New("当前平台不支持 Windows DPAPI 凭据加密，已拒绝明文保存 API Key")
}

func unprotectAPIKey(cipherB64 string) (string, error) {
	if cipherB64 == "" {
		return "", nil
	}
	return "", errors.New("当前平台无法解密 Windows DPAPI 加密的 API Key")
}

func isHardlinkedFileUnix(path string) bool {
	info, err := os.Lstat(path)
	if err != nil || !info.Mode().IsRegular() {
		return false
	}
	if st, ok := info.Sys().(*syscall.Stat_t); ok && st.Nlink > 1 {
		return true
	}
	return false
}

func writeFileAtomic(path string, data []byte, perm os.FileMode) error {
	dir := filepath.Dir(path)
	if err := checkSafeWorkspacePath(dir, path); err != nil {
		return err
	}
	if isHardlinkedFileUnix(path) {
		return fmt.Errorf("拒绝覆写存在多硬链接的目标文件：%s", path)
	}

	f, err := os.CreateTemp(dir, "."+filepath.Base(path)+".*.tmp")
	if err != nil {
		return err
	}
	tmpPath := f.Name()
	cleanup := true
	defer func() {
		if cleanup {
			_ = os.Remove(tmpPath)
		}
	}()

	if err := f.Chmod(perm); err != nil {
		_ = f.Close()
		return err
	}
	_, writeErr := f.Write(data)
	var syncErr error
	if writeErr == nil {
		syncErr = f.Sync()
	}
	closeErr := f.Close()
	if err := errors.Join(writeErr, syncErr, closeErr); err != nil {
		return err
	}

	if prefs.IsSymlinkOrReparsePath(path) || isHardlinkedFileUnix(path) {
		return fmt.Errorf("拒绝将临时文件替换到符号链接或硬链接目标：%s", path)
	}
	if err := os.Rename(tmpPath, path); err != nil {
		return err
	}
	cleanup = false
	return nil
}
