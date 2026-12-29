package desktop

import (
	"errors"
	"os"
	"path/filepath"
	"strings"

	"dotisle/settings/prefs"
)

// openDesktopHostLogFile 将桌面宿主 stderr 日志安全落盘至用户私有数据目录 Logs/desktop-host.log，
// 自动创建 Logs 目录并对数据目录、Logs 目录及日志文件本身执行符号链接/重解析点校验，阻断共享 %TEMP% 劫持。
func openDesktopHostLogFile(dataDir string) (*os.File, error) {
	cleaned := strings.TrimSpace(dataDir)
	if cleaned == "" {
		return nil, errors.New("桌面宿主数据目录为空")
	}
	if prefs.IsSymlinkOrReparsePath(cleaned) {
		return nil, errors.New("桌面宿主数据目录为非法符号链接或重解析点")
	}
	logsDir := filepath.Join(cleaned, "Logs")
	if info, err := os.Lstat(logsDir); err == nil {
		if prefs.IsSymlinkOrReparsePath(logsDir) || !info.IsDir() {
			return nil, errors.New("桌面宿主日志目录非法或为重解析点")
		}
	} else if !os.IsNotExist(err) {
		return nil, err
	} else if err := os.MkdirAll(logsDir, 0o700); err != nil {
		return nil, err
	}
	if prefs.IsSymlinkOrReparsePath(logsDir) {
		return nil, errors.New("桌面宿主日志目录为非法符号链接或重解析点")
	}
	logPath := filepath.Join(logsDir, "desktop-host.log")
	if prefs.IsSymlinkOrReparsePath(logPath) {
		return nil, errors.New("桌面宿主日志文件为非法符号链接或重解析点")
	}
	return os.OpenFile(logPath, os.O_CREATE|os.O_WRONLY|os.O_TRUNC, 0o600)
}
