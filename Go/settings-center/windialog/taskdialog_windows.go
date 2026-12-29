//go:build windows

package windialog

import (
	"fmt"
	"log"
	"runtime"
	"unsafe"

	"golang.org/x/sys/windows"
	"golang.org/x/sys/windows/registry"
)

var (
	comctl32               = windows.NewLazySystemDLL("comctl32.dll")
	procTaskDialogIndirect = comctl32.NewProc("TaskDialogIndirect")
	dwmapi                 = windows.NewLazySystemDLL("dwmapi.dll")
	procDwmSetWindowAttr   = dwmapi.NewProc("DwmSetWindowAttribute")
)

// IsSystemDarkTheme 读取 Windows 当前应用深色主题设置。
func IsSystemDarkTheme() bool {
	k, err := registry.OpenKey(registry.CURRENT_USER, `Software\Microsoft\Windows\CurrentVersion\Themes\Personalize`, registry.QUERY_VALUE)
	if err != nil {
		return false
	}
	defer k.Close()
	val, _, err := k.GetIntegerValue("AppsUseLightTheme")
	if err != nil {
		return false
	}
	return val == 0
}

func applyImmersiveDarkTitleBar(hwnd uintptr) {
	if hwnd == 0 || procDwmSetWindowAttr.Find() != nil {
		return
	}
	dark := int32(1)
	const dwmwaUseImmersiveDarkMode = 20
	const dwmwaUseImmersiveDarkModeLegacy = 19
	hr, _, _ := procDwmSetWindowAttr.Call(hwnd, dwmwaUseImmersiveDarkMode, uintptr(unsafe.Pointer(&dark)), unsafe.Sizeof(dark))
	if hr != 0 {
		procDwmSetWindowAttr.Call(hwnd, dwmwaUseImmersiveDarkModeLegacy, uintptr(unsafe.Pointer(&dark)), unsafe.Sizeof(dark))
	}
}

var taskDialogDarkCallback = windows.NewCallback(func(hwnd uintptr, msg uint32, wParam, lParam, refData uintptr) uintptr {
	if msg == TDNCreated && hwnd != 0 && refData != 0 {
		applyImmersiveDarkTitleBar(hwnd)
	}
	return 0 // S_OK
})

// ShowTaskDialog 使用现代 comctl32 v6 TaskDialogIndirect 展示系统提示框。
// 严禁静默回退至老式提示框；若调用失败则记录诊断日志并返回错误。
func ShowTaskDialog(spec TaskDialogSpec) error {
	if err := ValidateTaskDialogSpec(spec); err != nil {
		return err
	}
	if err := procTaskDialogIndirect.Find(); err != nil {
		log.Printf("[windialog] TaskDialogIndirect 不可用: %v", err)
		return fmt.Errorf("TaskDialogIndirect 不可用: %w", err)
	}

	titlePtr, err := windows.UTF16PtrFromString(spec.WindowTitle)
	if err != nil {
		return err
	}
	var instrPtr *uint16
	if spec.MainInstruction != "" {
		instrPtr, err = windows.UTF16PtrFromString(spec.MainInstruction)
		if err != nil {
			return err
		}
	}
	var contentPtr *uint16
	if spec.Content != "" {
		contentPtr, err = windows.UTF16PtrFromString(spec.Content)
		if err != nil {
			return err
		}
	}

	flags := TDFAllowDialogCancellation | TDFSizeToContent
	if spec.ParentHWND != 0 {
		flags |= TDFPositionRelativeToWin
	}
	icon := TDInformationIcon
	if spec.IsError {
		icon = TDErrorIcon
	}
	var darkData uint64
	if spec.DarkMode {
		darkData = 1
	}

	packed := PackTaskDialogConfig64(TaskDialogPointers{
		ParentHWND:     uint64(spec.ParentHWND),
		Flags:          flags,
		CommonButtons:  TDCBFOKButton,
		WindowTitlePtr: uint64(uintptr(unsafe.Pointer(titlePtr))),
		MainIcon:       icon,
		MainInstrPtr:   uint64(uintptr(unsafe.Pointer(instrPtr))),
		ContentPtr:     uint64(uintptr(unsafe.Pointer(contentPtr))),
		CallbackPtr:    uint64(taskDialogDarkCallback),
		CallbackData:   darkData,
	})

	hr, _, _ := procTaskDialogIndirect.Call(uintptr(unsafe.Pointer(&packed[0])), 0, 0, 0)
	runtime.KeepAlive(titlePtr)
	runtime.KeepAlive(instrPtr)
	runtime.KeepAlive(contentPtr)
	runtime.KeepAlive(packed)

	if err := CheckTaskDialogResult(uint32(hr)); err != nil {
		log.Printf("[windialog] %v", err)
		return err
	}
	return nil
}
