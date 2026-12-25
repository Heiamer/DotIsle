//go:build windows

package lyrics

import (
	"sync"
	"sync/atomic"
	"unsafe"

	"golang.org/x/sys/windows"
)

var (
	tbMap       = windows.NewLazySystemDLL("kernel32.dll").NewProc("LCMapStringEx")
	tbCRT       = windows.NewLazySystemDLL("msvcrt.dll")
	tbLowerProc = tbCRT.NewProc("towlower")
	tbSpaceProc = tbCRT.NewProc("iswspace")
	tbAlnumProc = tbCRT.NewProc("iswalnum")
)

var (
	tbLocaleOnce sync.Once
	tbLocalePtr  *uint16
)

func tbZHCNLocale() *uint16 {
	tbLocaleOnce.Do(func() {
		tbLocalePtr, _ = windows.UTF16PtrFromString("zh-CN")
	})
	return tbLocalePtr
}

// tbCharCache caches Win32 msvcrt towlower/iswspace/iswalnum results per UTF-16
// code unit (>= 128). Bit layout:
//
//	bit 31:    initialized flag
//	bit 17:    iswspace != 0
//	bit 16:    iswalnum != 0
//	bits 0-15: towlower result
var tbCharCache [65536]atomic.Uint32

const (
	tbCharInitMask  uint32 = 1 << 31
	tbCharSpaceMask uint32 = 1 << 17
	tbCharAlnumMask uint32 = 1 << 16
)

func tbCharInfo(u uint16) uint32 {
	if v := tbCharCache[u].Load(); v&tbCharInitMask != 0 {
		return v
	}
	low, _, _ := tbLowerProc.Call(uintptr(u))
	sp, _, _ := tbSpaceProc.Call(uintptr(u))
	al, _, _ := tbAlnumProc.Call(uintptr(u))
	v := tbCharInitMask | uint32(low&0xffff)
	if sp != 0 {
		v |= tbCharSpaceMask
	}
	if al != 0 {
		v |= tbCharAlnumMask
	}
	tbCharCache[u].Store(v)
	return v
}

func tbLowerUnit(u uint16) uint16 {
	if u < 128 {
		if u >= 'A' && u <= 'Z' {
			return u + ('a' - 'A')
		}
		return u
	}
	return uint16(tbCharInfo(u) & 0xffff)
}

func tbSpaceUnit(u uint16) bool {
	if u < 128 {
		return u == ' ' || (u >= '\t' && u <= '\r')
	}
	return tbCharInfo(u)&tbCharSpaceMask != 0
}

func tbAlnumUnit(u uint16) bool {
	if u < 128 {
		return (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z')
	}
	return tbCharInfo(u)&tbCharAlnumMask != 0
}

const tbSimpleCacheLimit = 4096

var (
	tbSimpleMu    sync.RWMutex
	tbSimpleCache = make(map[string]string, 256)
)

func tbSimpleOS(s string) string {
	if s == "" || tbIsASCII(s) {
		return s
	}
	tbSimpleMu.RLock()
	if cached, ok := tbSimpleCache[s]; ok {
		tbSimpleMu.RUnlock()
		return cached
	}
	tbSimpleMu.RUnlock()

	in := make([]uint16, 0, len(s))
	for _, r := range s {
		in = append(in, uint16(tbUnit(r)))
	}
	locale := tbZHCNLocale()
	n, _, _ := tbMap.Call(uintptr(unsafe.Pointer(locale)), 0x02000000, uintptr(unsafe.Pointer(&in[0])), uintptr(len(in)), 0, 0, 0, 0, 0)
	if n == 0 {
		return s
	}
	out := make([]uint16, n)
	got, _, _ := tbMap.Call(uintptr(unsafe.Pointer(locale)), 0x02000000, uintptr(unsafe.Pointer(&in[0])), uintptr(len(in)), uintptr(unsafe.Pointer(&out[0])), n, 0, 0, 0)
	if got != n {
		return s
	}
	r := make([]rune, len(out))
	for i, v := range out {
		r[i] = tbRune(uintptr(v))
	}
	res := string(r)

	tbSimpleMu.Lock()
	if len(tbSimpleCache) >= tbSimpleCacheLimit {
		clear(tbSimpleCache)
	}
	tbSimpleCache[s] = res
	tbSimpleMu.Unlock()
	return res
}
