//go:build windows

package ui

import (
	"log"

	"dotisle/settings/windialog"
	"golang.org/x/sys/windows"
)

// saveBackupFileDialog 通过现代 COM IFileSaveDialog 打开保存对话框（COM STA + FOS_NOCHANGEDIR + FOS_OVERWRITEPROMPT），
// 返回所选 .json 路径；用户取消或异常返回空字符串。
func saveBackupFileDialog(owner uintptr, title, filter, defaultName, initialDir string) string {
	path, cancelled, err := windialog.SaveFile(uintptr(windows.HWND(owner)), title, windialog.ParseDoubleNulFilter(filter), defaultName, "json", initialDir)
	if err != nil {
		log.Printf("[ui] COM IFileSaveDialog save backup failed: %v", err)
		return ""
	}
	if cancelled {
		return ""
	}
	return path
}
