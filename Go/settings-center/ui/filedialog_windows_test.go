//go:build windows

package ui

import "testing"

func TestOpenFileDialogFlagsIncludeNoChangeDir(t *testing.T) {
	flags := openFileDialogFlags()
	if flags&ofnNoChangeDir == 0 {
		t.Fatalf("openFileDialogFlags() = 0x%x, missing OFN_NOCHANGEDIR (0x%x)", flags, ofnNoChangeDir)
	}
	if flags&ofnExplorer == 0 || flags&ofnFileMustExist == 0 || flags&ofnPathMustExist == 0 {
		t.Fatalf("openFileDialogFlags() = 0x%x, missing core explorer/file/path flags", flags)
	}
}

func TestShouldUninitializeCOM(t *testing.T) {
	if !shouldUninitializeCOM(0) {
		t.Fatal("S_OK (0) must call CoUninitialize")
	}
	if !shouldUninitializeCOM(1) {
		t.Fatal("S_FALSE (1) must call CoUninitialize")
	}
	if shouldUninitializeCOM(0x80010106) {
		t.Fatal("RPC_E_CHANGED_MODE must NOT call CoUninitialize")
	}
	if shouldUninitializeCOM(0x80004005) {
		t.Fatal("E_FAIL must NOT call CoUninitialize")
	}
}
