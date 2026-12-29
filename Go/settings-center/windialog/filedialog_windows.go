//go:build windows

package windialog

import (
	"fmt"
	"runtime"
	"syscall"
	"unsafe"

	"golang.org/x/sys/windows"
)

const (
	coinitApartmentThreaded = 0x2
	coinitDisableOle1DDE    = 0x4
	rpcEChangedMode         = 0x80010106
	clsctxInprocServer      = 0x1
	sigdnFileSysPath        = 0x80058000
)

var (
	ole32                     = windows.NewLazySystemDLL("ole32.dll")
	procCoInitializeEx        = ole32.NewProc("CoInitializeEx")
	procCoUninitialize        = ole32.NewProc("CoUninitialize")
	procCoCreateInstance      = ole32.NewProc("CoCreateInstance")
	procCoTaskMemFree         = ole32.NewProc("CoTaskMemFree")
	shell32                   = windows.NewLazySystemDLL("shell32.dll")
	procSHCreateItemFromParse = shell32.NewProc("SHCreateItemFromParsingName")
)

var (
	clsidFileOpenDialog = windows.GUID{Data1: 0xDC1C5A9C, Data2: 0xE88A, Data3: 0x4DDE, Data4: [8]byte{0xA5, 0xA1, 0x60, 0xF8, 0x2A, 0x20, 0xAE, 0xF7}}
	iidIFileOpenDialog  = windows.GUID{Data1: 0xD57C7288, Data2: 0xD4AD, Data3: 0x4768, Data4: [8]byte{0xBE, 0x02, 0x9D, 0x96, 0x95, 0x32, 0xD9, 0x60}}
	clsidFileSaveDialog = windows.GUID{Data1: 0xC0B4E2F3, Data2: 0xBA21, Data3: 0x4773, Data4: [8]byte{0x8D, 0xBA, 0x33, 0x5E, 0xC9, 0x46, 0xEB, 0x8B}}
	iidIFileSaveDialog  = windows.GUID{Data1: 0x84BCCD23, Data2: 0x5FDE, Data3: 0x4CDB, Data4: [8]byte{0xAE, 0xA4, 0xAF, 0x64, 0xB8, 0x3D, 0x78, 0xAB}}
	iidIShellItem       = windows.GUID{Data1: 0x43826D1E, Data2: 0xE718, Data3: 0x42EE, Data4: [8]byte{0xBC, 0x55, 0xA1, 0xE2, 0x61, 0xC3, 0x7B, 0xFE}}
)

type comObject struct {
	vtbl *[32]uintptr
}

type comFilterSpec struct {
	Name *uint16
	Spec *uint16
}

func (o *comObject) release() {
	if o == nil {
		return
	}
	syscall.SyscallN(o.vtbl[2], uintptr(unsafe.Pointer(o)))
}

// RunOnCOMSTA 确保 COM IFileDialog 在 COM STA 线程上执行；
// 若当前线程已初始化为 MTA（RPC_E_CHANGED_MODE），则派发至独立新建 STA 操作系统线程。
func RunOnCOMSTA(fn func()) {
	runtime.LockOSThread()
	hr, _, _ := procCoInitializeEx.Call(0, coinitApartmentThreaded|coinitDisableOle1DDE)
	switch uint32(hr) {
	case 0, 1: // S_OK or S_FALSE
		defer func() {
			procCoUninitialize.Call()
			runtime.UnlockOSThread()
		}()
		fn()
	case rpcEChangedMode:
		runtime.UnlockOSThread()
		done := make(chan struct{})
		go func() {
			defer close(done)
			runtime.LockOSThread()
			defer runtime.UnlockOSThread()
			subHr, _, _ := procCoInitializeEx.Call(0, coinitApartmentThreaded|coinitDisableOle1DDE)
			if uint32(subHr) == 0 || uint32(subHr) == 1 {
				defer procCoUninitialize.Call()
			}
			fn()
		}()
		<-done
	default:
		defer runtime.UnlockOSThread()
		fn()
	}
}

// OpenFile 通过现代 COM IFileOpenDialog 打开文件选择器，完整支持超过 260 字符的长路径。
// 严格区分用户取消（cancelled=true, err=nil）与真实 COM 异常；严禁回退老式文件对话框。
func OpenFile(owner uintptr, title string, filters []FileFilterSpec, initialDir string) (path string, cancelled bool, err error) {
	return runCommonFileDialog(ModeOpenFile, owner, title, filters, "", "", initialDir)
}

// SaveFile 通过现代 COM IFileSaveDialog 打开保存文件选择器，强制启用 FOS_NOCHANGEDIR 与 FOS_OVERWRITEPROMPT。
func SaveFile(owner uintptr, title string, filters []FileFilterSpec, defaultName, defaultExt, initialDir string) (path string, cancelled bool, err error) {
	return runCommonFileDialog(ModeSaveFile, owner, title, filters, defaultName, defaultExt, initialDir)
}

// PickFolder 通过现代 COM IFileOpenDialog（FOS_PICKFOLDERS）打开文件夹选择器，完整支持长路径。
func PickFolder(owner uintptr, title, initialDir string) (path string, cancelled bool, err error) {
	return runCommonFileDialog(ModePickFolder, owner, title, nil, "", "", initialDir)
}

func runCommonFileDialog(mode FileDialogMode, owner uintptr, title string, filters []FileFilterSpec, defaultName, defaultExt, initialDir string) (path string, cancelled bool, err error) {
	RunOnCOMSTA(func() {
		clsid := &clsidFileOpenDialog
		iid := &iidIFileOpenDialog
		if mode == ModeSaveFile {
			clsid = &clsidFileSaveDialog
			iid = &iidIFileSaveDialog
		}

		var dlg *comObject
		hr, _, _ := procCoCreateInstance.Call(
			uintptr(unsafe.Pointer(clsid)),
			0,
			clsctxInprocServer,
			uintptr(unsafe.Pointer(iid)),
			uintptr(unsafe.Pointer(&dlg)),
		)
		if uint32(hr) != HRESULT_OK || dlg == nil {
			err = fmt.Errorf("CoCreateInstance(IFileDialog) 失败（HRESULT=0x%08X）", uint32(hr))
			return
		}
		defer dlg.release()

		// IFileDialog::GetOptions (slot 10) / SetOptions (slot 9)
		var currentOpts uint32
		hr, _, _ = syscall.SyscallN(dlg.vtbl[10], uintptr(unsafe.Pointer(dlg)), uintptr(unsafe.Pointer(&currentOpts)))
		if uint32(hr) != HRESULT_OK {
			err = fmt.Errorf("IFileDialog::GetOptions 失败（HRESULT=0x%08X）", uint32(hr))
			return
		}
		desiredOpts := currentOpts | BuildFileDialogFlags(mode)
		hr, _, _ = syscall.SyscallN(dlg.vtbl[9], uintptr(unsafe.Pointer(dlg)), uintptr(desiredOpts))
		if uint32(hr) != HRESULT_OK {
			err = fmt.Errorf("IFileDialog::SetOptions 失败（HRESULT=0x%08X）", uint32(hr))
			return
		}

		// IFileDialog::SetTitle (slot 17)
		if title != "" {
			if titlePtr, uerr := windows.UTF16PtrFromString(title); uerr == nil {
				syscall.SyscallN(dlg.vtbl[17], uintptr(unsafe.Pointer(dlg)), uintptr(unsafe.Pointer(titlePtr)))
				runtime.KeepAlive(titlePtr)
			}
		}

		// IFileDialog::SetFileTypes (slot 4) — 仅文件模式生效
		if mode != ModePickFolder && len(filters) > 0 {
			specs := make([]comFilterSpec, 0, len(filters))
			pins := make([]*uint16, 0, len(filters)*2)
			for _, f := range filters {
				np, err1 := windows.UTF16PtrFromString(f.Name)
				pp, err2 := windows.UTF16PtrFromString(f.Pattern)
				if err1 != nil || err2 != nil {
					continue
				}
				pins = append(pins, np, pp)
				specs = append(specs, comFilterSpec{Name: np, Spec: pp})
			}
			if len(specs) > 0 {
				syscall.SyscallN(dlg.vtbl[4], uintptr(unsafe.Pointer(dlg)), uintptr(len(specs)), uintptr(unsafe.Pointer(&specs[0])))
				runtime.KeepAlive(specs)
				runtime.KeepAlive(pins)
			}
		}

		// IFileDialog::SetDefaultExtension (slot 22)
		if mode == ModeSaveFile && defaultExt != "" {
			if extPtr, uerr := windows.UTF16PtrFromString(defaultExt); uerr == nil {
				syscall.SyscallN(dlg.vtbl[22], uintptr(unsafe.Pointer(dlg)), uintptr(unsafe.Pointer(extPtr)))
				runtime.KeepAlive(extPtr)
			}
		}

		// IFileDialog::SetFileName (slot 15)
		if mode == ModeSaveFile && defaultName != "" {
			if namePtr, uerr := windows.UTF16PtrFromString(defaultName); uerr == nil {
				syscall.SyscallN(dlg.vtbl[15], uintptr(unsafe.Pointer(dlg)), uintptr(unsafe.Pointer(namePtr)))
				runtime.KeepAlive(namePtr)
			}
		}

		// IFileDialog::SetFolder (slot 12)
		if initialDir != "" {
			if dirPtr, uerr := windows.UTF16PtrFromString(initialDir); uerr == nil {
				var folderItem *comObject
				shr, _, _ := procSHCreateItemFromParse.Call(
					uintptr(unsafe.Pointer(dirPtr)),
					0,
					uintptr(unsafe.Pointer(&iidIShellItem)),
					uintptr(unsafe.Pointer(&folderItem)),
				)
				runtime.KeepAlive(dirPtr)
				if uint32(shr) == HRESULT_OK && folderItem != nil {
					syscall.SyscallN(dlg.vtbl[12], uintptr(unsafe.Pointer(dlg)), uintptr(unsafe.Pointer(folderItem)))
					folderItem.release()
				}
			}
		}

		// IModalWindow::Show (slot 3)
		hr, _, _ = syscall.SyscallN(dlg.vtbl[3], uintptr(unsafe.Pointer(dlg)), owner)
		cancelled, err = ClassifyFileDialogHRESULT(uint32(hr))
		if cancelled || err != nil {
			return
		}

		// IFileDialog::GetResult (slot 20)
		var item *comObject
		hr, _, _ = syscall.SyscallN(dlg.vtbl[20], uintptr(unsafe.Pointer(dlg)), uintptr(unsafe.Pointer(&item)))
		if uint32(hr) != HRESULT_OK || item == nil {
			err = fmt.Errorf("IFileDialog::GetResult 失败（HRESULT=0x%08X）", uint32(hr))
			return
		}
		defer item.release()

		// IShellItem::GetDisplayName (slot 5) — SIGDN_FILESYSPATH 完整支持 >260 字符长路径
		var namePtr *uint16
		hr, _, _ = syscall.SyscallN(item.vtbl[5], uintptr(unsafe.Pointer(item)), uintptr(sigdnFileSysPath), uintptr(unsafe.Pointer(&namePtr)))
		if uint32(hr) != HRESULT_OK || namePtr == nil {
			err = fmt.Errorf("IShellItem::GetDisplayName 失败（HRESULT=0x%08X）", uint32(hr))
			return
		}
		defer procCoTaskMemFree.Call(uintptr(unsafe.Pointer(namePtr)))

		path = NormalizeLongDialogPath(windows.UTF16PtrToString(namePtr))
	})
	return path, cancelled, err
}
