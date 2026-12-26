package localapi

import (
	"fmt"
	"strings"
)

// isValidWindowsSID 严格校验 Windows SID 字符串格式（如 S-1-5-21-3623811015-3361044348-30300820-1013），
// 防止 SDDL 注入（拒绝分号、括号、空白、非数字子权限或空段）。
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

// buildDiscoveryFileSDDL 构造受保护的令牌发现文件 SDDL：
//   - D:P：受保护 DACL（阻断父目录继承，禁止同机其他用户通过继承读取 bearer token）
//   - (A;;FA;;;SY)：允许 SYSTEM 完全控制
//   - (A;;FA;;;<userSID>)：仅允许当前登录用户 SID 完全控制
func buildDiscoveryFileSDDL(userSID string) (string, error) {
	if !isValidWindowsSID(userSID) {
		return "", fmt.Errorf("invalid windows user SID for discovery file ACL")
	}
	return "D:P(A;;FA;;;SY)(A;;FA;;;" + userSID + ")", nil
}

// verifyDiscoveryFileSDDL 对 SDDL 字符串执行 fail-closed 策略自检，
// 确保仅授予 SYSTEM 与当前用户权限，严格拒绝宽泛主体（WD/AU/AN/BU 等）。
func verifyDiscoveryFileSDDL(sddl, expectedUserSID string) bool {
	if !isValidWindowsSID(expectedUserSID) {
		return false
	}
	if !strings.HasPrefix(sddl, "D:P") {
		return false
	}
	forbiddenTrustees := []string{
		";;;WD)",
		";;;AU)",
		";;;AN)",
		";;;BU)",
		";;;IU)",
		";;;NU)",
		";;;BG)",
		";;;S-1-1-0)",
		";;;S-1-5-11)",
		";;;S-1-5-7)",
	}
	for _, forbidden := range forbiddenTrustees {
		if strings.Contains(sddl, forbidden) {
			return false
		}
	}
	expected := "D:P(A;;FA;;;SY)(A;;FA;;;" + expectedUserSID + ")"
	return sddl == expected
}
