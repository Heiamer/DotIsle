//go:build !windows

package ui

func saveBackupFileDialog(_ uintptr, _, _, _, _ string) string { return "" }
