//go:build windows

package diagnostics

import (
	"fmt"

	"golang.org/x/sys/windows"
)

// OSVersionString 通过 RtlGetVersion 直接读取真实 Windows 版本与内部版本号，不派生任何外部子进程。
func OSVersionString() string {
	v := windows.RtlGetVersion()
	if v == nil || v.MajorVersion == 0 {
		return "Windows (unknown)"
	}
	name := fmt.Sprintf("Windows %d.%d", v.MajorVersion, v.MinorVersion)
	if v.MajorVersion == 10 && v.MinorVersion == 0 {
		if v.BuildNumber >= 22000 {
			name = "Windows 11"
		} else {
			name = "Windows 10"
		}
	}
	return fmt.Sprintf("%s (Build %d.%d.%d)", name, v.MajorVersion, v.MinorVersion, v.BuildNumber)
}
