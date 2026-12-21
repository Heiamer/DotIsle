//go:build windows

package ui

import (
	"path/filepath"
	"syscall"
	"unsafe"
)

const ofnOverwritePrompt = 0x2

var procGetSaveFileName = comdlg32.NewProc("GetSaveFileNameW")

// saveBackupFileDialog shows the Windows Save File picker for JSON backups.
// Returns "" when cancelled.
func saveBackupFileDialog(owner uintptr, title, filter, defaultName, initialDir string) string {
	utf16 := func(s string) *uint16 {
		p, _ := syscall.UTF16PtrFromString(s)
		return p
	}
	var filterBuf []uint16
	for _, r := range filter {
		filterBuf = append(filterBuf, uint16(r))
	}
	filterBuf = append(filterBuf, 0, 0)
	fileBuf := make([]uint16, 1024)
	if defaultName != "" {
		if defU16, err := syscall.UTF16FromString(defaultName); err == nil && len(defU16) < len(fileBuf) {
			copy(fileBuf, defU16)
		}
	}
	var initPtr *uint16
	if initialDir != "" {
		initPtr = utf16(initialDir)
	}
	ofn := openFileName{
		StructSize: uint32(unsafe.Sizeof(openFileName{})),
		Owner:      owner,
		Filter:     &filterBuf[0],
		File:       &fileBuf[0],
		MaxFile:    uint32(len(fileBuf)),
		InitialDir: initPtr,
		Title:      utf16(title),
		DefExt:     utf16("json"),
		Flags:      ofnExplorer | ofnPathMustExist | ofnOverwritePrompt | ofnHideReadOnly,
	}
	r, _, _ := procGetSaveFileName.Call(uintptr(unsafe.Pointer(&ofn)))
	if r == 0 {
		return ""
	}
	selected := syscall.UTF16ToString(fileBuf)
	if selected != "" && filepath.Ext(selected) == "" {
		selected += ".json"
	}
	return selected
}
