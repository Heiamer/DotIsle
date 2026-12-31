//go:build windows

package ui

import (
	"unicode/utf16"
	"unsafe"

	"golang.org/x/sys/windows"
)

const ofnOverwritePrompt = 0x00000002

var procGetSaveFileName = comdlg32.NewProc("GetSaveFileNameW")

// saveBackupFileDialog 选择 .json 备份的保存位置。
func saveBackupFileDialog(owner uintptr, title, filter, defaultName, initialDir string) string {
	return saveFileDialog(owner, title, filter, defaultName, initialDir, "json")
}

// saveFileDialog 打开 Windows 原生保存对话框，返回所选路径；取消返回空字符串。
func saveFileDialog(owner uintptr, title, filter, defaultName, initialDir, extension string) string {
	utf16Ptr := func(s string) *uint16 {
		p, _ := windows.UTF16PtrFromString(s)
		return p
	}
	filterBuf := utf16.Encode([]rune(filter))
	if len(filterBuf) < 2 || filterBuf[len(filterBuf)-1] != 0 || filterBuf[len(filterBuf)-2] != 0 {
		filterBuf = append(filterBuf, 0, 0)
	}
	fileBuf := make([]uint16, 1024)
	if defaultName != "" {
		encoded := utf16.Encode([]rune(defaultName))
		if len(encoded) < len(fileBuf) {
			copy(fileBuf, encoded)
		}
	}
	var initPtr *uint16
	if initialDir != "" {
		initPtr = utf16Ptr(initialDir)
	}
	var defExt *uint16
	if extension != "" {
		defExt = utf16Ptr(extension)
	}
	ofn := openFileName{
		StructSize: uint32(unsafe.Sizeof(openFileName{})),
		Owner:      owner,
		Filter:     &filterBuf[0],
		File:       &fileBuf[0],
		MaxFile:    uint32(len(fileBuf)),
		InitialDir: initPtr,
		Title:      utf16Ptr(title),
		DefExt:     defExt,
		Flags:      ofnExplorer | ofnPathMustExist | ofnOverwritePrompt | ofnHideReadOnly,
	}
	r, _, _ := procGetSaveFileName.Call(uintptr(unsafe.Pointer(&ofn)))
	if r == 0 {
		return ""
	}
	return windows.UTF16ToString(fileBuf)
}
