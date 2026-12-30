package widgetstudio

import (
	"errors"
	"fmt"
	"path/filepath"
	"strings"

	"dotisle/settings/prefs"
)

// isValidWindowsSID 严格校验 Windows SID 字符串格式，防止 SDDL 注入。
func isValidWindowsSID(sid string) bool {
	if len(sid) < 7 || len(sid) > 184 {
		return false
	}
	if !strings.HasPrefix(sid, "S-") {
		return false
	}
	parts := strings.Split(sid[2:], "-")
	if len(parts) < 3 {
		return false
	}
	for _, part := range parts {
		if len(part) == 0 || len(part) > 10 {
			return false
		}
		for i := 0; i < len(part); i++ {
			if part[i] < '0' || part[i] > '9' {
				return false
			}
		}
	}
	return true
}

// buildProviderFileSDDL 构造仅允许 SYSTEM 与当前登录用户访问的受保护 SDDL（阻断父目录继承）。
func buildProviderFileSDDL(userSID string) (string, error) {
	if !isValidWindowsSID(userSID) {
		return "", errors.New("无效的 Windows 用户 SID，无法构造受保护文件 DACL")
	}
	return "D:P(A;;FA;;;SY)(A;;FA;;;" + userSID + ")", nil
}

// verifyProviderFileSDDL 对 SDDL 字符串执行 fail-closed 自检，确保不含宽泛主体。
func verifyProviderFileSDDL(sddl, expectedUserSID string) bool {
	if !isValidWindowsSID(expectedUserSID) || !strings.HasPrefix(sddl, "D:P") {
		return false
	}
	for _, forbidden := range []string{
		";;;WD)", ";;;AU)", ";;;AN)", ";;;BU)", ";;;IU)",
		";;;NU)", ";;;BG)", ";;;S-1-1-0)", ";;;S-1-5-11)", ";;;S-1-5-7)",
	} {
		if strings.Contains(sddl, forbidden) {
			return false
		}
	}
	return sddl == "D:P(A;;FA;;;SY)(A;;FA;;;"+expectedUserSID+")"
}

// checkSafeWorkspacePath 校验工作区目录、父目录及目标路径均不是符号链接或 Windows 重解析点。
func checkSafeWorkspacePath(workspaceDir, targetPath string) error {
	cleanDir := filepath.Clean(workspaceDir)
	parentDir := filepath.Dir(cleanDir)
	if parentDir != "" && parentDir != cleanDir && prefs.IsSymlinkOrReparsePath(parentDir) {
		return fmt.Errorf("拒绝访问符号链接或重解析点目录：%s", parentDir)
	}
	if prefs.IsSymlinkOrReparsePath(cleanDir) {
		return fmt.Errorf("拒绝访问符号链接或重解析点工作区目录：%s", cleanDir)
	}
	if targetPath != "" {
		cleanTarget := filepath.Clean(targetPath)
		if prefs.IsSymlinkOrReparsePath(cleanTarget) {
			return fmt.Errorf("拒绝跟随符号链接或重解析点文件：%s", cleanTarget)
		}
	}
	return nil
}
