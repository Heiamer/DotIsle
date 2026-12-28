//go:build !windows

package ui

func attachProcessToKillOnCloseJob(pid int) func() {
	return func() {}
}
