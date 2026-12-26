//go:build windows

package localapi

import (
	"fmt"
	"runtime"

	"golang.org/x/sys/windows"
)

// applyDiscoveryFileACL 为 api-endpoint.json 施加受保护的当前用户专属 Windows DACL，
// 阻断父目录 ACL 继承，仅允许 SYSTEM 与当前进程用户 SID 读写 bearer token。
func applyDiscoveryFileACL(path string) error {
	if path == "" {
		return fmt.Errorf("discovery file path is empty")
	}
	tokenUser, err := windows.GetCurrentProcessToken().GetTokenUser()
	if err != nil {
		return fmt.Errorf("query current process user SID: %w", err)
	}
	if tokenUser == nil || tokenUser.User.Sid == nil {
		return fmt.Errorf("current process token user SID is nil")
	}
	userSID := tokenUser.User.Sid.String()
	sddl, err := buildDiscoveryFileSDDL(userSID)
	if err != nil {
		return err
	}
	if !verifyDiscoveryFileSDDL(sddl, userSID) {
		return fmt.Errorf("discovery file SDDL policy verification failed")
	}
	sd, err := windows.SecurityDescriptorFromString(sddl)
	if err != nil {
		return fmt.Errorf("parse discovery file SDDL: %w", err)
	}
	dacl, defaulted, err := sd.DACL()
	if err != nil {
		return fmt.Errorf("extract discovery file DACL: %w", err)
	}
	if dacl == nil || defaulted {
		return fmt.Errorf("discovery file DACL is missing or defaulted")
	}
	const secInfo = windows.DACL_SECURITY_INFORMATION | windows.PROTECTED_DACL_SECURITY_INFORMATION
	err = windows.SetNamedSecurityInfo(path, windows.SE_FILE_OBJECT, secInfo, nil, nil, dacl, nil)
	runtime.KeepAlive(sd)
	if err != nil {
		return fmt.Errorf("apply protected DACL to %s: %w", path, err)
	}
	return nil
}
