//go:build windows

// Win64 ABI notes: dotisle_service_call returns a 16-byte Buffer, which arrives through
// a hidden pointer as the first argument; dotisle_service_free takes the Buffer by
// pointer, as the ABI passes aggregates larger than 8 bytes by reference.
package themes

import (
	"encoding/json"
	"fmt"
	"path/filepath"
	"sync"
	"unsafe"

	"golang.org/x/sys/windows"
)

type buffer struct {
	Ptr *byte
	Len uintptr
}

type library struct {
	module *windows.DLL
	call   *windows.Proc
	free   *windows.Proc
}

var (
	mu     sync.Mutex
	loader = newLibraryLoader[library](defaultLibraryRetryCooldown, nil)
)

// open loads dotisle_themes.dll and validates its manifest the way
// dotisle_module_api does. Any partial failure releases the loaded DLL handle.
func open() (*library, error) {
	dir := moduleDir()
	if dir == "" {
		return nil, fmt.Errorf("模块目录不可用")
	}
	path := filepath.Join(dir, "dotisle_themes.dll")
	module, err := windows.LoadDLL(path)
	if err != nil {
		return nil, fmt.Errorf("无法加载 %s：%v", path, err)
	}
	loaded := false
	defer func() {
		if !loaded {
			_ = module.Release()
		}
	}()
	call, err := module.FindProc("dotisle_service_call")
	if err != nil {
		return nil, fmt.Errorf("模块缺少服务接口")
	}
	free, err := module.FindProc("dotisle_service_free")
	if err != nil {
		return nil, fmt.Errorf("模块缺少服务接口")
	}
	l := &library{module: module, call: call, free: free}
	// The manifest must say themes/ABI 1 before any call goes through.
	var manifest map[string]any
	if err := l.invoke(map[string]any{"method": "describe"}, &manifest); err != nil {
		return nil, err
	}
	if manifest["abi"] != float64(1) || manifest["id"] != "themes" {
		return nil, fmt.Errorf("模块与 CORE 不兼容")
	}
	loaded = true
	return l, nil
}

func get() (*library, error) {
	return loader.getOrOpen(open)
}

func (l *library) invoke(request map[string]any, out any) error {
	input, err := json.Marshal(request)
	if err != nil {
		return err
	}
	if len(input) > 4*1024*1024 {
		return fmt.Errorf("模块请求过大")
	}
	var result buffer
	// Hidden return pointer first, then (ptr, len).
	r, _, callErr := l.call.Call(
		uintptr(unsafe.Pointer(&result)),
		uintptr(unsafe.Pointer(&input[0])),
		uintptr(len(input)),
	)
	if r == 0 && callErr != windows.ERROR_INVALID_PARAMETER {
		// Non-zero returns are the norm; a zero pointer means failure.
		if result.Ptr == nil {
			return fmt.Errorf("模块返回空缓冲区")
		}
	}
	if result.Ptr == nil {
		return fmt.Errorf("模块返回空缓冲区")
	}
	defer func() {
		if result.Ptr != nil {
			l.free.Call(uintptr(unsafe.Pointer(&result)))
		}
	}()
	if result.Len > 4*1024*1024 {
		return fmt.Errorf("模块响应过大")
	}
	reply := make([]byte, result.Len)
	copy(reply, unsafe.Slice(result.Ptr, result.Len))
	var envelope struct {
		Ok    bool            `json:"ok"`
		Value json.RawMessage `json:"value"`
		Error string          `json:"error"`
	}
	if err := json.Unmarshal(reply, &envelope); err != nil {
		return err
	}
	if !envelope.Ok {
		return fmt.Errorf("%s", envelope.Error)
	}
	if out == nil {
		return nil
	}
	return json.Unmarshal(envelope.Value, out)
}

func callService(method string, args map[string]any, out any) error {
	l, err := get()
	if err != nil {
		return err
	}
	mu.Lock()
	defer mu.Unlock()
	return l.invoke(map[string]any{"method": method, "args": args}, out)
}
