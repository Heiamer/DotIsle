//go:build !windows

package localapi

import (
	"fmt"
	"os"
)

// applyDiscoveryFileACL 在非 Windows 平台将令牌发现文件权限收紧为 0600（仅当前用户可读写）。
func applyDiscoveryFileACL(path string) error {
	if path == "" {
		return fmt.Errorf("discovery file path is empty")
	}
	return os.Chmod(path, 0600)
}
