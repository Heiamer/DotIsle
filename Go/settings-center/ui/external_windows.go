//go:build windows

package ui

import (
	"errors"
	"os"
	"path/filepath"

	"dotisle/settings/i18n"
	"golang.org/x/sys/windows"
)

func (a *App) openExternalTarget(target string) error {
	if a.openExternal != nil {
		return a.openExternal(target)
	}
	verb, err := windows.UTF16PtrFromString("open")
	if err != nil {
		return err
	}
	value, err := windows.UTF16PtrFromString(target)
	if err != nil {
		return err
	}
	if err := windows.ShellExecute(0, verb, value, nil, nil, 1); err != nil {
		return errors.New("无法打开目标位置")
	}
	return nil
}

func (a *App) resolvePluginExamplesDir() string {
	var roots []string
	if a.examplesBaseDir != "" {
		roots = append(roots, a.examplesBaseDir)
	}
	if exe, err := os.Executable(); err == nil && exe != "" {
		roots = append(roots, filepath.Dir(exe))
	}
	if a.Data != "" {
		roots = append(roots, filepath.Dir(a.Data))
	}
	for _, root := range roots {
		for _, rel := range []string{
			filepath.Join("Examples", "hello"),
			"Examples",
			filepath.Join("examples", "plugins", "hello"),
			filepath.Join("examples", "plugins"),
		} {
			candidate := filepath.Join(root, rel)
			if info, err := os.Stat(candidate); err == nil && info.IsDir() {
				return candidate
			}
		}
	}
	return ""
}

func (a *App) openPluginExamplesDir() {
	dir := a.resolvePluginExamplesDir()
	if dir == "" {
		a.pushToast("未找到示例目录（Examples/hello）")
		return
	}
	if err := a.openExternalTarget(dir); err != nil {
		a.pushToast(i18n.Tf("center.toast.open_examples_failed", dir))
	}
}
