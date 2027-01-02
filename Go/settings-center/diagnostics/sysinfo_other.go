//go:build !windows

package diagnostics

import "runtime"

func OSVersionString() string {
	return runtime.GOOS + "/" + runtime.GOARCH
}
