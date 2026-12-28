//go:build windows

package ui

import (
	"unsafe"

	"golang.org/x/sys/windows"
)

// attachProcessToKillOnCloseJob 将登录辅助浏览器子进程加入启用了
// JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE 的 Windows Job Object，
// 确保主进程意外退出或登录流程结束时整个浏览器进程树被自动清理。
func attachProcessToKillOnCloseJob(pid int) func() {
	if pid <= 0 {
		return func() {}
	}
	job, err := windows.CreateJobObject(nil, nil)
	if err != nil {
		return func() {}
	}
	var info windows.JOBOBJECT_EXTENDED_LIMIT_INFORMATION
	info.BasicLimitInformation.LimitFlags = windows.JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
	if _, err := windows.SetInformationJobObject(
		job,
		windows.JobObjectExtendedLimitInformation,
		uintptr(unsafe.Pointer(&info)),
		uint32(unsafe.Sizeof(info)),
	); err != nil {
		_ = windows.CloseHandle(job)
		return func() {}
	}
	proc, err := windows.OpenProcess(windows.PROCESS_SET_QUOTA|windows.PROCESS_TERMINATE, false, uint32(pid))
	if err != nil {
		_ = windows.CloseHandle(job)
		return func() {}
	}
	assignErr := windows.AssignProcessToJobObject(job, proc)
	_ = windows.CloseHandle(proc)
	if assignErr != nil {
		_ = windows.CloseHandle(job)
		return func() {}
	}
	return func() {
		_ = windows.CloseHandle(job)
	}
}
