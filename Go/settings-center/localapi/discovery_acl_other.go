//go:build !windows

package localapi

import "os"

func createDiscoveryTemp(dir string) (*os.File, error) {
	// CreateTemp requests owner-only permissions before writing any data.
	return os.CreateTemp(dir, ".api-endpoint-*")
}
