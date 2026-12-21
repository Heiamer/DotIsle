//go:build windows

// Native file and folder pickers using pure-Go Windows COM IFileOpenDialog /
// IFileSaveDialog (no cgo) with FOS_NOCHANGEDIR and FOS_PICKFOLDERS, plus a
// safe comdlg32 fallback that always sets OFN_NOCHANGEDIR (0x00000008) if COM
// initialization fails.
package ui

import (
	"errors"
	"fmt"
	"runtime"
	"strings"
	"syscall"
	"unsafe"

	"golang.org/x/sys/windows"
)

const (
	ofnOverwritePrompt  = 0x00000002
	ofnHideReadOnly     = 0x00000004
	ofnNoChangeDir      = 0x00000008
	ofnAllowMultiSelect = 0x00000200
	ofnPathMustExist    = 0x00000800
	ofnFileMustExist    = 0x00001000
	ofnExplorer         = 0x00080000

	fosOverwritePrompt = 0x00000002
	fosNoChangeDir     = 0x00000008
	fosPickFolders     = 0x00000020
	fosForceFileSystem = 0x00000040
	fosPathMustExist   = 0x00000800
	fosFileMustExist   = 0x00001000

	clsctxInprocServer      = 0x1
	coinitApartmentThreaded = 0x2
	coinitDisableOle1Dde    = 0x4
	sigdnFileSysPath        = 0x80058000
	hrErrorCancelled        = 0x800704C7
	hrRpcEChangedMode       = 0x80010106
)

var (
	clsidFileOpenDialog = windows.GUID{Data1: 0xDC1C5A9C, Data2: 0xE88A, Data3: 0x4DDE, Data4: [8]byte{0xA5, 0xA1, 0x60, 0xF8, 0x2A, 0x20, 0xAE, 0xF7}}
	clsidFileSaveDialog = windows.GUID{Data1: 0xC0B4E2F3, Data2: 0xBA21, Data3: 0x4773, Data4: [8]byte{0x8D, 0xBA, 0x33, 0x5E, 0xC9, 0x46, 0xEB, 0x8B}}
	iidIFileOpenDialog  = windows.GUID{Data1: 0xD57C7288, Data2: 0xD4AD, Data3: 0x4768, Data4: [8]byte{0xBE, 0x02, 0x9D, 0x96, 0x95, 0x32, 0xD9, 0x60}}
	iidIFileSaveDialog  = windows.GUID{Data1: 0x84BCCD23, Data2: 0x5FDE, Data3: 0x4CDB, Data4: [8]byte{0xAE, 0xA4, 0xAF, 0x64, 0xB8, 0x3D, 0x78, 0xAB}}
	iidIShellItem       = windows.GUID{Data1: 0x43826D1E, Data2: 0xE718, Data3: 0x42EE, Data4: [8]byte{0xBC, 0x55, 0xA1, 0xE2, 0x61, 0xC3, 0x7B, 0xFE}}
)

type openFileName struct {
	StructSize    uint32
	Owner         uintptr
	Instance      uintptr
	Filter        *uint16
	CustomFilter  *uint16
	MaxCustFilter uint32
	FilterIndex   uint32
	File          *uint16
	MaxFile       uint32
	FileTitle     *uint16
	MaxFileTitle  uint32
	InitialDir    *uint16
	Title         *uint16
	Flags         uint32
	FileOffset    uint16
	FileExtension uint16
	DefExt        *uint16
	CustData      uintptr
	FnHook        uintptr
	TemplateName  *uint16
	PvReserved    uintptr
	DwReserved    uint32
	FlagsEx       uint32
}

type comdlgFilterSpec struct {
	Name *uint16
	Spec *uint16
}

type filterSpecPair struct {
	Name string
	Spec string
}

type iFileDialogVtbl struct {
	QueryInterface      uintptr
	AddRef              uintptr
	Release             uintptr
	Show                uintptr
	SetFileTypes        uintptr
	SetFileTypeIndex    uintptr
	GetFileTypeIndex    uintptr
	Advise              uintptr
	Unadvise            uintptr
	SetOptions          uintptr
	GetOptions          uintptr
	SetDefaultFolder    uintptr
	SetFolder           uintptr
	GetFolder           uintptr
	GetCurrentSelection uintptr
	SetFileName         uintptr
	GetFileName         uintptr
	SetTitle            uintptr
	SetOkButtonLabel    uintptr
	SetFileNameLabel    uintptr
	GetResult           uintptr
	AddPlace            uintptr
	SetDefaultExtension uintptr
	Close               uintptr
	SetClientGuid       uintptr
	ClearClientData     uintptr
	SetFilter           uintptr
}

type iFileDialog struct {
	vtbl *iFileDialogVtbl
}

func (d *iFileDialog) Release() {
	if d != nil && d.vtbl != nil {
		syscall.SyscallN(d.vtbl.Release, uintptr(unsafe.Pointer(d)))
	}
}

func (d *iFileDialog) Show(owner uintptr) uint32 {
	r, _, _ := syscall.SyscallN(d.vtbl.Show, uintptr(unsafe.Pointer(d)), owner)
	return uint32(r)
}

func (d *iFileDialog) SetFileTypes(specs []comdlgFilterSpec) uint32 {
	if len(specs) == 0 {
		return 0
	}
	r, _, _ := syscall.SyscallN(d.vtbl.SetFileTypes, uintptr(unsafe.Pointer(d)), uintptr(len(specs)), uintptr(unsafe.Pointer(&specs[0])))
	return uint32(r)
}

func (d *iFileDialog) SetFileTypeIndex(index uint32) uint32 {
	r, _, _ := syscall.SyscallN(d.vtbl.SetFileTypeIndex, uintptr(unsafe.Pointer(d)), uintptr(index))
	return uint32(r)
}

func (d *iFileDialog) SetOptions(opts uint32) uint32 {
	r, _, _ := syscall.SyscallN(d.vtbl.SetOptions, uintptr(unsafe.Pointer(d)), uintptr(opts))
	return uint32(r)
}

func (d *iFileDialog) GetOptions() (uint32, uint32) {
	var opts uint32
	r, _, _ := syscall.SyscallN(d.vtbl.GetOptions, uintptr(unsafe.Pointer(d)), uintptr(unsafe.Pointer(&opts)))
	return opts, uint32(r)
}

func (d *iFileDialog) SetFolder(item *iShellItem) uint32 {
	r, _, _ := syscall.SyscallN(d.vtbl.SetFolder, uintptr(unsafe.Pointer(d)), uintptr(unsafe.Pointer(item)))
	return uint32(r)
}

func (d *iFileDialog) SetFileName(name *uint16) uint32 {
	r, _, _ := syscall.SyscallN(d.vtbl.SetFileName, uintptr(unsafe.Pointer(d)), uintptr(unsafe.Pointer(name)))
	return uint32(r)
}

func (d *iFileDialog) SetTitle(title *uint16) uint32 {
	r, _, _ := syscall.SyscallN(d.vtbl.SetTitle, uintptr(unsafe.Pointer(d)), uintptr(unsafe.Pointer(title)))
	return uint32(r)
}

func (d *iFileDialog) GetResult() (*iShellItem, uint32) {
	var item *iShellItem
	r, _, _ := syscall.SyscallN(d.vtbl.GetResult, uintptr(unsafe.Pointer(d)), uintptr(unsafe.Pointer(&item)))
	return item, uint32(r)
}

func (d *iFileDialog) SetDefaultExtension(ext *uint16) uint32 {
	r, _, _ := syscall.SyscallN(d.vtbl.SetDefaultExtension, uintptr(unsafe.Pointer(d)), uintptr(unsafe.Pointer(ext)))
	return uint32(r)
}

type iShellItemVtbl struct {
	QueryInterface uintptr
	AddRef         uintptr
	Release        uintptr
	BindToHandler  uintptr
	GetParent      uintptr
	GetDisplayName uintptr
	GetAttributes  uintptr
	Compare        uintptr
}

type iShellItem struct {
	vtbl *iShellItemVtbl
}

func (s *iShellItem) Release() {
	if s != nil && s.vtbl != nil {
		syscall.SyscallN(s.vtbl.Release, uintptr(unsafe.Pointer(s)))
	}
}

func (s *iShellItem) FileSystemPath() (string, error) {
	var ptr *uint16
	r, _, _ := syscall.SyscallN(s.vtbl.GetDisplayName, uintptr(unsafe.Pointer(s)), sigdnFileSysPath, uintptr(unsafe.Pointer(&ptr)))
	if int32(r) < 0 || ptr == nil {
		return "", fmt.Errorf("IShellItem::GetDisplayName failed: 0x%08x", uint32(r))
	}
	defer procCoTaskMemFree.Call(uintptr(unsafe.Pointer(ptr)))
	return windows.UTF16PtrToString(ptr), nil
}

var (
	comdlg32                        = windows.NewLazySystemDLL("comdlg32.dll")
	procGetOpenFileName             = comdlg32.NewProc("GetOpenFileNameW")
	procGetSaveFileName             = comdlg32.NewProc("GetSaveFileNameW")
	shell32                         = windows.NewLazySystemDLL("shell32.dll")
	procSHCreateItemFromParsingName = shell32.NewProc("SHCreateItemFromParsingName")
	ole32                           = windows.NewLazySystemDLL("ole32.dll")
	procCoInitializeEx              = ole32.NewProc("CoInitializeEx")
	procCoUninitialize              = ole32.NewProc("CoUninitialize")
	procCoCreateInstance            = ole32.NewProc("CoCreateInstance")
	procCoTaskMemFree               = ole32.NewProc("CoTaskMemFree")

	// Replaceable hooks for deterministic unit tests.
	coInitExFn = func(reserved, coInit uintptr) uint32 {
		r, _, _ := procCoInitializeEx.Call(reserved, coInit)
		return uint32(r)
	}
	getOpenFileNameFn = func(ofn *openFileName) bool {
		r, _, _ := procGetOpenFileName.Call(uintptr(unsafe.Pointer(ofn)))
		return r != 0
	}
	getSaveFileNameFn = func(ofn *openFileName) bool {
		r, _, _ := procGetSaveFileName.Call(uintptr(unsafe.Pointer(ofn)))
		return r != 0
	}
)

func openFileComOptions() uint32 {
	return fosForceFileSystem | fosFileMustExist | fosPathMustExist | fosNoChangeDir
}

func saveFileComOptions() uint32 {
	return fosForceFileSystem | fosPathMustExist | fosOverwritePrompt | fosNoChangeDir
}

func openFolderComOptions() uint32 {
	return fosPickFolders | fosForceFileSystem | fosPathMustExist | fosNoChangeDir
}

func openFileFallbackFlags() uint32 {
	return ofnExplorer | ofnFileMustExist | ofnPathMustExist | ofnHideReadOnly | ofnNoChangeDir
}

func saveFileFallbackFlags() uint32 {
	return ofnExplorer | ofnPathMustExist | ofnOverwritePrompt | ofnNoChangeDir
}

// parseFilterSpecs converts a legacy Win32 double-NUL filter string
// ("desc\0*.ext;*.ext2\0...") into COMDLG_FILTERSPEC pairs.
func parseFilterSpecs(filter string) []filterSpecPair {
	if filter == "" {
		return nil
	}
	parts := strings.Split(filter, "\x00")
	var specs []filterSpecPair
	for i := 0; i+1 < len(parts); i += 2 {
		name := parts[i]
		spec := parts[i+1]
		if name == "" || spec == "" {
			break
		}
		specs = append(specs, filterSpecPair{Name: name, Spec: spec})
	}
	return specs
}

func runInSTA(fn func() (string, error)) (string, error) {
	runtime.LockOSThread()
	hr := coInitExFn(0, coinitApartmentThreaded|coinitDisableOle1Dde)
	if hr == 0 || hr == 1 {
		defer runtime.UnlockOSThread()
		defer procCoUninitialize.Call()
		return fn()
	}
	runtime.UnlockOSThread()
	if hr == hrRpcEChangedMode {
		// Current thread is already in MTA; spin up a dedicated STA OS thread.
		type res struct {
			path string
			err  error
		}
		ch := make(chan res, 1)
		go func() {
			runtime.LockOSThread()
			defer runtime.UnlockOSThread()
			subHr := coInitExFn(0, coinitApartmentThreaded|coinitDisableOle1Dde)
			if subHr != 0 && subHr != 1 {
				ch <- res{err: fmt.Errorf("CoInitializeEx(STA) failed: 0x%08x", subHr)}
				return
			}
			defer procCoUninitialize.Call()
			p, err := fn()
			ch <- res{path: p, err: err}
		}()
		r := <-ch
		return r.path, r.err
	}
	return "", fmt.Errorf("CoInitializeEx failed: 0x%08x", hr)
}

func createShellItem(path string) *iShellItem {
	if path == "" || procSHCreateItemFromParsingName.Find() != nil {
		return nil
	}
	p, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return nil
	}
	var item *iShellItem
	r, _, _ := procSHCreateItemFromParsingName.Call(
		uintptr(unsafe.Pointer(p)),
		0,
		uintptr(unsafe.Pointer(&iidIShellItem)),
		uintptr(unsafe.Pointer(&item)),
	)
	runtime.KeepAlive(p)
	if int32(r) < 0 {
		return nil
	}
	return item
}

type comDialogParams struct {
	clsid       *windows.GUID
	iid         *windows.GUID
	owner       uintptr
	title       string
	filter      string
	initialDir  string
	defaultName string
	defExt      string
	options     uint32
}

func createAndConfigureFileDialog(p comDialogParams) (*iFileDialog, func(), error) {
	var dlg *iFileDialog
	r, _, _ := procCoCreateInstance.Call(
		uintptr(unsafe.Pointer(p.clsid)),
		0,
		clsctxInprocServer,
		uintptr(unsafe.Pointer(p.iid)),
		uintptr(unsafe.Pointer(&dlg)),
	)
	if int32(r) < 0 || dlg == nil {
		return nil, nil, fmt.Errorf("CoCreateInstance(IFileDialog) failed: 0x%08x", uint32(r))
	}

	var keepAlive []any
	existing, hr := dlg.GetOptions()
	if int32(hr) >= 0 {
		dlg.SetOptions(existing | p.options)
	} else {
		dlg.SetOptions(p.options)
	}

	if p.title != "" {
		if titlePtr, err := windows.UTF16PtrFromString(p.title); err == nil {
			keepAlive = append(keepAlive, titlePtr)
			dlg.SetTitle(titlePtr)
		}
	}

	if pairs := parseFilterSpecs(p.filter); len(pairs) > 0 {
		specs := make([]comdlgFilterSpec, 0, len(pairs))
		for _, pair := range pairs {
			namePtr, err1 := windows.UTF16PtrFromString(pair.Name)
			specPtr, err2 := windows.UTF16PtrFromString(pair.Spec)
			if err1 == nil && err2 == nil {
				keepAlive = append(keepAlive, namePtr, specPtr)
				specs = append(specs, comdlgFilterSpec{Name: namePtr, Spec: specPtr})
			}
		}
		if len(specs) > 0 {
			keepAlive = append(keepAlive, specs)
			dlg.SetFileTypes(specs)
			dlg.SetFileTypeIndex(1)
		}
	}

	if p.defaultName != "" {
		if namePtr, err := windows.UTF16PtrFromString(p.defaultName); err == nil {
			keepAlive = append(keepAlive, namePtr)
			dlg.SetFileName(namePtr)
		}
	}

	if p.defExt != "" {
		if extPtr, err := windows.UTF16PtrFromString(strings.TrimPrefix(p.defExt, ".")); err == nil {
			keepAlive = append(keepAlive, extPtr)
			dlg.SetDefaultExtension(extPtr)
		}
	}

	if p.initialDir != "" {
		if folder := createShellItem(p.initialDir); folder != nil {
			dlg.SetFolder(folder)
			folder.Release()
		}
	}

	cleanup := func() {
		runtime.KeepAlive(keepAlive)
		dlg.Release()
	}
	return dlg, cleanup, nil
}

func showComFileDialog(p comDialogParams) (string, error) {
	return runInSTA(func() (string, error) {
		dlg, cleanup, err := createAndConfigureFileDialog(p)
		if err != nil {
			return "", err
		}
		defer cleanup()

		hr := dlg.Show(p.owner)
		if hr == hrErrorCancelled {
			return "", nil
		}
		if int32(hr) < 0 {
			return "", fmt.Errorf("IFileDialog::Show failed: 0x%08x", hr)
		}
		item, resHr := dlg.GetResult()
		if int32(resHr) < 0 || item == nil {
			return "", errors.New("IFileDialog::GetResult failed")
		}
		defer item.Release()
		return item.FileSystemPath()
	})
}

func buildFilterUTF16(filter string) []uint16 {
	var filterBuf []uint16
	for _, r := range filter {
		filterBuf = append(filterBuf, uint16(r))
	}
	filterBuf = append(filterBuf, 0, 0)
	return filterBuf
}

func openFileDialogFallback(owner uintptr, title, filter, initialDir string) string {
	utf16 := func(s string) *uint16 {
		p, _ := windows.UTF16PtrFromString(s)
		return p
	}
	filterBuf := buildFilterUTF16(filter)
	fileBuf := make([]uint16, 1024)
	var initPtr *uint16
	if initialDir != "" {
		initPtr = utf16(initialDir)
	}
	titlePtr := utf16(title)
	ofn := openFileName{
		StructSize: uint32(unsafe.Sizeof(openFileName{})),
		Owner:      owner,
		Filter:     &filterBuf[0],
		File:       &fileBuf[0],
		MaxFile:    uint32(len(fileBuf)),
		InitialDir: initPtr,
		Title:      titlePtr,
		Flags:      openFileFallbackFlags(),
	}
	ok := getOpenFileNameFn(&ofn)
	runtime.KeepAlive(filterBuf)
	runtime.KeepAlive(initPtr)
	runtime.KeepAlive(titlePtr)
	if !ok {
		return ""
	}
	return windows.UTF16ToString(fileBuf)
}

func saveFileDialogFallback(owner uintptr, title, filter, initialDir, defaultName, defExt string) string {
	utf16 := func(s string) *uint16 {
		p, _ := windows.UTF16PtrFromString(s)
		return p
	}
	filterBuf := buildFilterUTF16(filter)
	fileBuf := make([]uint16, 1024)
	if defaultName != "" {
		if u, err := windows.UTF16FromString(defaultName); err == nil {
			copy(fileBuf, u)
		}
	}
	var initPtr *uint16
	if initialDir != "" {
		initPtr = utf16(initialDir)
	}
	var defExtPtr *uint16
	if defExt != "" {
		defExtPtr = utf16(defExt)
	}
	titlePtr := utf16(title)
	ofn := openFileName{
		StructSize: uint32(unsafe.Sizeof(openFileName{})),
		Owner:      owner,
		Filter:     &filterBuf[0],
		File:       &fileBuf[0],
		MaxFile:    uint32(len(fileBuf)),
		InitialDir: initPtr,
		Title:      titlePtr,
		DefExt:     defExtPtr,
		Flags:      saveFileFallbackFlags(),
	}
	ok := getSaveFileNameFn(&ofn)
	runtime.KeepAlive(filterBuf)
	runtime.KeepAlive(initPtr)
	runtime.KeepAlive(defExtPtr)
	runtime.KeepAlive(titlePtr)
	if !ok {
		return ""
	}
	return windows.UTF16ToString(fileBuf)
}

// openFileDialog shows a modern COM IFileOpenDialog file picker; filter is
// "desc\0*.ext;*.ext2\0" double-NUL terminated. Returns "" when cancelled.
// Falls back to GetOpenFileNameW with OFN_NOCHANGEDIR if COM fails.
func openFileDialog(owner uintptr, title, filter, initialDir string) string {
	path, err := showComFileDialog(comDialogParams{
		clsid:      &clsidFileOpenDialog,
		iid:        &iidIFileOpenDialog,
		owner:      owner,
		title:      title,
		filter:     filter,
		initialDir: initialDir,
		options:    openFileComOptions(),
	})
	if err == nil {
		return path
	}
	return openFileDialogFallback(owner, title, filter, initialDir)
}

// saveFileDialog shows a modern COM IFileSaveDialog picker; returns "" when
// cancelled. Falls back to GetSaveFileNameW with OFN_NOCHANGEDIR if COM fails.
func saveFileDialog(owner uintptr, title, filter, initialDir, defaultName, defExt string) string {
	path, err := showComFileDialog(comDialogParams{
		clsid:       &clsidFileSaveDialog,
		iid:         &iidIFileSaveDialog,
		owner:       owner,
		title:       title,
		filter:      filter,
		initialDir:  initialDir,
		defaultName: defaultName,
		defExt:      defExt,
		options:     saveFileComOptions(),
	})
	if err == nil {
		return path
	}
	return saveFileDialogFallback(owner, title, filter, initialDir, defaultName, defExt)
}

// openFolderDialog shows a modern COM IFileOpenDialog with FOS_PICKFOLDERS and
// FOS_NOCHANGEDIR; returns "" when cancelled or unavailable.
func openFolderDialog(owner uintptr, title string) string {
	path, err := showComFileDialog(comDialogParams{
		clsid:   &clsidFileOpenDialog,
		iid:     &iidIFileOpenDialog,
		owner:   owner,
		title:   title,
		options: openFolderComOptions(),
	})
	if err != nil {
		return ""
	}
	return path
}
