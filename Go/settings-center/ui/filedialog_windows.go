//go:build windows

// 现代 COM IFileOpenDialog 文件与文件夹选择器封装（完整支持超过 260 字符的长路径，
// 统一在 COM STA 线程执行并强制开启 FOS_NOCHANGEDIR，严禁回退老式文件对话框）。
package ui

import (
	"log"

	"dotisle/settings/windialog"
	"golang.org/x/sys/windows"
)

// runOnCOMSTA 复用 windialog 统一 COM STA 调度器。
func runOnCOMSTA(fn func()) {
	windialog.RunOnCOMSTA(fn)
}

// openFileDialog 通过现代 COM IFileOpenDialog 打开文件选择器；取消或失败返回空字符串。
func openFileDialog(owner uintptr, title, filter, initialDir string) string {
	path, cancelled, err := windialog.OpenFile(uintptr(windows.HWND(owner)), title, windialog.ParseDoubleNulFilter(filter), initialDir)
	if err != nil {
		log.Printf("[ui] COM IFileOpenDialog open file failed: %v", err)
		return ""
	}
	if cancelled {
		return ""
	}
	return path
}

// openFolderDialog 通过现代 COM IFileOpenDialog（FOS_PICKFOLDERS）打开目录选择器；取消或失败返回空字符串。
func openFolderDialog(owner uintptr, title string) string {
	path, cancelled, err := windialog.PickFolder(owner, title, "")
	if err != nil {
		log.Printf("[ui] COM IFileOpenDialog pick folder failed: %v", err)
		return ""
	}
	if cancelled {
		return ""
	}
	return path
}
