//go:build windows

package localapi

import (
	"crypto/rand"
	"encoding/hex"
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"unsafe"

	"golang.org/x/sys/windows"
)

// Protect the file at creation, before any handle can observe the token.
func createDiscoveryTemp(dir string) (*os.File, error) {
	tokenUser, err := windows.GetCurrentProcessToken().GetTokenUser()
	if err != nil {
		return nil, fmt.Errorf("query current process user SID: %w", err)
	}
	if tokenUser == nil || tokenUser.User.Sid == nil {
		return nil, fmt.Errorf("current process token user SID is nil")
	}
	userSID := tokenUser.User.Sid.String()
	sddl, err := buildDiscoveryFileSDDL(userSID)
	if err != nil {
		return nil, err
	}
	if !verifyDiscoveryFileSDDL(sddl, userSID) {
		return nil, fmt.Errorf("discovery file SDDL policy verification failed")
	}
	sd, err := windows.SecurityDescriptorFromString(sddl)
	if err != nil {
		return nil, fmt.Errorf("parse discovery file SDDL: %w", err)
	}
	dacl, defaulted, err := sd.DACL()
	if err != nil {
		return nil, fmt.Errorf("extract discovery file DACL: %w", err)
	}
	if dacl == nil || defaulted {
		return nil, fmt.Errorf("discovery file DACL is missing or defaulted")
	}
	var nonce [16]byte
	if _, err := rand.Read(nonce[:]); err != nil {
		return nil, err
	}
	path := filepath.Join(dir, ".api-endpoint-"+hex.EncodeToString(nonce[:]))
	name, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return nil, err
	}
	sa := windows.SecurityAttributes{SecurityDescriptor: sd}
	sa.Length = uint32(unsafe.Sizeof(sa))
	h, err := windows.CreateFile(name, windows.GENERIC_WRITE, 0, &sa, windows.CREATE_NEW, windows.FILE_ATTRIBUTE_NORMAL, 0)
	runtime.KeepAlive(sd)
	if err != nil {
		return nil, fmt.Errorf("create protected discovery file: %w", err)
	}
	return os.NewFile(uintptr(h), path), nil
}
