package main

import (
	"errors"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
)

const (
	nativeCenterExeName = "DotIsle.Center.Native.exe"
	shimHopEnvKey       = "DOTISLE_CENTER_SHIM_HOP"
)

const (
	exitCodeOK             = 0
	exitCodeLaunchFailed   = 1
	exitCodeMissingTarget  = 2
	exitCodeRecursiveGuard = 3
)

type shimOptions struct {
	executablePath func() (string, error)
	environ        func() []string
	getenv         func(string) string
	stat           func(string) (os.FileInfo, error)
	evalSymlinks   func(string) (string, error)
	launch         func(target string, args []string, dir string, env []string) error
}

func defaultShimOptions() shimOptions {
	return shimOptions{
		executablePath: os.Executable,
		environ:        os.Environ,
		getenv:         os.Getenv,
		stat:           os.Stat,
		evalSymlinks:   filepath.EvalSymlinks,
		launch:         defaultLaunch,
	}
}

func defaultLaunch(target string, args []string, dir string, env []string) error {
	cmd := exec.Command(target, args...)
	cmd.Dir = dir
	cmd.Env = env
	return cmd.Start()
}

func resolveCanonicalPath(path string, evalSymlinks func(string) (string, error)) string {
	cleaned := filepath.Clean(path)
	if abs, err := filepath.Abs(cleaned); err == nil {
		cleaned = abs
	}
	if evalSymlinks != nil {
		if resolved, err := evalSymlinks(cleaned); err == nil && resolved != "" {
			cleaned = filepath.Clean(resolved)
		}
	}
	return cleaned
}

func sameExecutable(selfPath, targetPath string, selfInfo, targetInfo os.FileInfo) bool {
	if selfInfo != nil && targetInfo != nil && os.SameFile(selfInfo, targetInfo) {
		return true
	}
	return strings.EqualFold(filepath.Clean(selfPath), filepath.Clean(targetPath))
}

func withShimHopEnv(env []string) []string {
	prefix := shimHopEnvKey + "="
	out := make([]string, 0, len(env)+1)
	replaced := false
	for _, entry := range env {
		if len(entry) >= len(prefix) && strings.EqualFold(entry[:len(prefix)], prefix) {
			if !replaced {
				out = append(out, shimHopEnvKey+"=1")
				replaced = true
			}
			continue
		}
		out = append(out, entry)
	}
	if !replaced {
		out = append(out, shimHopEnvKey+"=1")
	}
	return out
}

func runShim(args []string, stderr io.Writer, opts shimOptions) int {
	if stderr == nil {
		stderr = io.Discard
	}
	if opts.executablePath == nil {
		opts.executablePath = os.Executable
	}
	if opts.environ == nil {
		opts.environ = os.Environ
	}
	if opts.getenv == nil {
		opts.getenv = os.Getenv
	}
	if opts.stat == nil {
		opts.stat = os.Stat
	}
	if opts.evalSymlinks == nil {
		opts.evalSymlinks = filepath.EvalSymlinks
	}
	if opts.launch == nil {
		opts.launch = defaultLaunch
	}

	if strings.TrimSpace(opts.getenv(shimHopEnvKey)) != "" {
		fmt.Fprintf(stderr, "LyricIsland.Center.exe: refusing recursive forwarding launch (%s is already set)\n", shimHopEnvKey)
		return exitCodeRecursiveGuard
	}

	selfRaw, err := opts.executablePath()
	if err != nil || strings.TrimSpace(selfRaw) == "" {
		fmt.Fprintf(stderr, "LyricIsland.Center.exe: unable to determine current executable path: %v\n", err)
		return exitCodeLaunchFailed
	}

	selfDir := filepath.Dir(selfRaw)
	targetRaw := filepath.Join(selfDir, nativeCenterExeName)

	selfResolved := resolveCanonicalPath(selfRaw, opts.evalSymlinks)
	targetResolved := resolveCanonicalPath(targetRaw, opts.evalSymlinks)

	selfInfo, _ := opts.stat(selfRaw)
	targetInfo, statErr := opts.stat(targetRaw)
	if statErr != nil {
		if errors.Is(statErr, os.ErrNotExist) {
			fmt.Fprintf(stderr, "LyricIsland.Center.exe: native control center not found at %s (please reinstall or restore %s)\n", targetRaw, nativeCenterExeName)
		} else {
			fmt.Fprintf(stderr, "LyricIsland.Center.exe: unable to access %s: %v\n", targetRaw, statErr)
		}
		return exitCodeMissingTarget
	}
	if targetInfo.IsDir() {
		fmt.Fprintf(stderr, "LyricIsland.Center.exe: expected %s to be an executable file, but found a directory\n", targetRaw)
		return exitCodeMissingTarget
	}

	if sameExecutable(selfResolved, targetResolved, selfInfo, targetInfo) {
		fmt.Fprintf(stderr, "LyricIsland.Center.exe: refusing to launch self recursively (%s)\n", targetResolved)
		return exitCodeRecursiveGuard
	}

	childEnv := withShimHopEnv(opts.environ())
	if err := opts.launch(targetRaw, args, selfDir, childEnv); err != nil {
		fmt.Fprintf(stderr, "LyricIsland.Center.exe: failed to launch %s: %v\n", targetRaw, err)
		return exitCodeLaunchFailed
	}
	return exitCodeOK
}
