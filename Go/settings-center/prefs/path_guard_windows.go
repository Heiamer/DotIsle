//go:build windows

package prefs

import (
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"unsafe"

	"golang.org/x/sys/windows"
)

// IsSymlinkOrReparsePath 检查目标路径是否为符号链接或 Windows 重解析点。
func IsSymlinkOrReparsePath(path string) bool {
	return isSymlinkOrReparsePath(path)
}

func isSymlinkOrReparsePath(path string) bool {
	if path == "" {
		return false
	}
	p, err := windows.UTF16PtrFromString(path)
	if err == nil {
		attrs, aErr := windows.GetFileAttributes(p)
		if aErr == nil && (attrs&windows.FILE_ATTRIBUTE_REPARSE_POINT) != 0 {
			return true
		}
	}
	info, err := os.Lstat(path)
	if err == nil && info.Mode()&os.ModeSymlink != 0 {
		return true
	}
	return false
}

func isHardlinkedRegularFile(path string) bool {
	p, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return false
	}
	h, err := windows.CreateFile(
		p,
		windows.FILE_READ_ATTRIBUTES,
		windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE|windows.FILE_SHARE_DELETE,
		nil,
		windows.OPEN_EXISTING,
		windows.FILE_FLAG_OPEN_REPARSE_POINT,
		0,
	)
	if err != nil {
		return false
	}
	defer windows.CloseHandle(h)
	var info windows.ByHandleFileInformation
	if err := windows.GetFileInformationByHandle(h, &info); err != nil {
		return false
	}
	if (info.FileAttributes&windows.FILE_ATTRIBUTE_DIRECTORY) == 0 && info.NumberOfLinks > 1 {
		return true
	}
	return false
}

func resolveFinalPathForContainment(path string) (string, error) {
	p, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return "", err
	}
	h, err := windows.CreateFile(
		p,
		0,
		windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE|windows.FILE_SHARE_DELETE,
		nil,
		windows.OPEN_EXISTING,
		windows.FILE_FLAG_BACKUP_SEMANTICS,
		0,
	)
	if err != nil {
		return "", err
	}
	defer windows.CloseHandle(h)
	buf := make([]uint16, 260)
	const fileNameNormalized uint32 = 0x0
	for {
		n, err := windows.GetFinalPathNameByHandle(h, &buf[0], uint32(len(buf)), fileNameNormalized)
		if err != nil {
			return "", err
		}
		if int(n) < len(buf) {
			resolved := windows.UTF16ToString(buf[:n])
			return strings.ToLower(strings.ReplaceAll(resolved, `\`, "/")), nil
		}
		buf = make([]uint16, n+1)
	}
}

func inspectMailboxDpapiMetadata(dataDir string) (exists bool, accounts []MailboxMetadataEntry) {
	if strings.TrimSpace(dataDir) == "" {
		return false, nil
	}
	dpapiPath, ok := safeDataSubpath(dataDir, "mail-account.dpapi")
	if !ok {
		return false, nil
	}
	raw, err := readFileLimited(dpapiPath, 256*1024)
	if err != nil || len(raw) == 0 {
		return false, nil
	}
	exists = true

	in := windows.DataBlob{Size: uint32(len(raw)), Data: &raw[0]}
	var out windows.DataBlob
	const noUI = 1
	if err := windows.CryptUnprotectData(&in, nil, nil, 0, nil, noUI, &out); err != nil || out.Size == 0 || out.Data == nil {
		return exists, nil
	}
	defer windows.LocalFree(windows.Handle(uintptr(unsafe.Pointer(out.Data))))
	plain := unsafe.Slice(out.Data, int(out.Size))
	defer clear(plain)

	var parsed map[string]any
	if err := json.Unmarshal(plain, &parsed); err != nil {
		return exists, nil
	}
	extractAcc := func(m map[string]any) {
		addr, _ := m["Address"].(string)
		if addr == "" {
			addr, _ = m["address"].(string)
		}
		srv, _ := m["Server"].(string)
		if srv == "" {
			srv, _ = m["server"].(string)
		}
		if addr != "" && !IsSensitiveValueString(addr) {
			accounts = append(accounts, MailboxMetadataEntry{
				Address: strings.TrimSpace(addr),
				Server:  strings.TrimSpace(srv),
			})
		}
	}
	if arr, ok := parsed["accounts"].([]any); ok {
		for _, el := range arr {
			if m, ok := el.(map[string]any); ok {
				extractAcc(m)
			}
		}
	} else {
		extractAcc(parsed)
	}
	return exists, accounts
}

var _ = filepath.Clean
