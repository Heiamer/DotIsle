package main

import (
	"bytes"
	"errors"
	"io"
	"os"
	"path/filepath"
	"reflect"
	"slices"
	"strings"
	"testing"
)

func TestShimForwardsArgsAndSetsHopGuard(t *testing.T) {
	dir := t.TempDir()
	selfPath := filepath.Join(dir, "LyricIsland.Center.exe")
	targetPath := filepath.Join(dir, nativeCenterExeName)
	if err := os.WriteFile(selfPath, []byte("shim"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(targetPath, []byte("native"), 0o644); err != nil {
		t.Fatal(err)
	}

	var gotTarget, gotDir string
	var gotArgs, gotEnv []string
	var stderr bytes.Buffer

	opts := defaultShimOptions()
	opts.executablePath = func() (string, error) { return selfPath, nil }
	opts.environ = func() []string { return []string{"FOO=bar"} }
	opts.getenv = func(string) string { return "" }
	opts.launch = func(target string, args []string, workDir string, env []string) error {
		gotTarget = target
		gotArgs = append([]string(nil), args...)
		gotDir = workDir
		gotEnv = append([]string(nil), env...)
		return nil
	}

	inputArgs := []string{"--page=music", "--warm", "--data-dir", filepath.Join(dir, "Data")}
	code := runShim(inputArgs, &stderr, opts)
	if code != exitCodeOK {
		t.Fatalf("expected exit code %d, got %d (stderr=%q)", exitCodeOK, code, stderr.String())
	}
	if gotTarget != targetPath {
		t.Fatalf("expected target %q, got %q", targetPath, gotTarget)
	}
	if gotDir != dir {
		t.Fatalf("expected working dir %q, got %q", dir, gotDir)
	}
	if !reflect.DeepEqual(gotArgs, inputArgs) {
		t.Fatalf("expected args %v, got %v", inputArgs, gotArgs)
	}
	if !slices.Contains(gotEnv, shimHopEnvKey+"=1") {
		t.Fatalf("expected %s=1 in child env, got %v", shimHopEnvKey, gotEnv)
	}
	if stderr.Len() != 0 {
		t.Fatalf("expected empty stderr on success, got %q", stderr.String())
	}
}

func TestShimMissingNativeCenterReturnsDiagnosticError(t *testing.T) {
	dir := t.TempDir()
	selfPath := filepath.Join(dir, "LyricIsland.Center.exe")
	if err := os.WriteFile(selfPath, []byte("shim"), 0o644); err != nil {
		t.Fatal(err)
	}

	launched := false
	var stderr bytes.Buffer

	opts := defaultShimOptions()
	opts.executablePath = func() (string, error) { return selfPath, nil }
	opts.getenv = func(string) string { return "" }
	opts.launch = func(string, []string, string, []string) error {
		launched = true
		return nil
	}

	code := runShim([]string{"--page=settings"}, &stderr, opts)
	if code != exitCodeMissingTarget {
		t.Fatalf("expected exit code %d, got %d", exitCodeMissingTarget, code)
	}
	if launched {
		t.Fatal("shim must not attempt to launch missing target")
	}
	if !strings.Contains(stderr.String(), nativeCenterExeName) {
		t.Fatalf("expected diagnostic error mentioning %s, got %q", nativeCenterExeName, stderr.String())
	}
}

func TestShimRejectsDirectoryAsTarget(t *testing.T) {
	dir := t.TempDir()
	selfPath := filepath.Join(dir, "LyricIsland.Center.exe")
	targetPath := filepath.Join(dir, nativeCenterExeName)
	if err := os.WriteFile(selfPath, []byte("shim"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.Mkdir(targetPath, 0o755); err != nil {
		t.Fatal(err)
	}

	var stderr bytes.Buffer
	opts := defaultShimOptions()
	opts.executablePath = func() (string, error) { return selfPath, nil }
	opts.getenv = func(string) string { return "" }
	opts.launch = func(string, []string, string, []string) error {
		t.Fatal("launch must not be called when target is a directory")
		return nil
	}

	code := runShim(nil, &stderr, opts)
	if code != exitCodeMissingTarget {
		t.Fatalf("expected exit code %d, got %d", exitCodeMissingTarget, code)
	}
	if !strings.Contains(stderr.String(), "directory") {
		t.Fatalf("expected directory diagnostic message, got %q", stderr.String())
	}
}

func TestShimPreventsDirectSelfRecursion(t *testing.T) {
	dir := t.TempDir()
	// Simulate the shim itself being renamed to DotIsle.Center.Native.exe.
	selfPath := filepath.Join(dir, nativeCenterExeName)
	if err := os.WriteFile(selfPath, []byte("shim"), 0o644); err != nil {
		t.Fatal(err)
	}

	var stderr bytes.Buffer
	opts := defaultShimOptions()
	opts.executablePath = func() (string, error) { return selfPath, nil }
	opts.getenv = func(string) string { return "" }
	opts.launch = func(string, []string, string, []string) error {
		t.Fatal("launch must not be called when target resolves to self")
		return nil
	}

	code := runShim(nil, &stderr, opts)
	if code != exitCodeRecursiveGuard {
		t.Fatalf("expected exit code %d, got %d", exitCodeRecursiveGuard, code)
	}
	if !strings.Contains(stderr.String(), "recursively") {
		t.Fatalf("expected recursive guard diagnostic, got %q", stderr.String())
	}
}

func TestShimPreventsIndirectRecursionViaHopEnv(t *testing.T) {
	dir := t.TempDir()
	selfPath := filepath.Join(dir, "LyricIsland.Center.exe")
	targetPath := filepath.Join(dir, nativeCenterExeName)
	if err := os.WriteFile(selfPath, []byte("shim"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(targetPath, []byte("native"), 0o644); err != nil {
		t.Fatal(err)
	}

	var stderr bytes.Buffer
	opts := defaultShimOptions()
	opts.executablePath = func() (string, error) { return selfPath, nil }
	opts.getenv = func(k string) string {
		if k == shimHopEnvKey {
			return "1"
		}
		return ""
	}
	opts.launch = func(string, []string, string, []string) error {
		t.Fatal("launch must not be called when hop guard env is set")
		return nil
	}

	code := runShim(nil, &stderr, opts)
	if code != exitCodeRecursiveGuard {
		t.Fatalf("expected exit code %d, got %d", exitCodeRecursiveGuard, code)
	}
	if !strings.Contains(stderr.String(), shimHopEnvKey) {
		t.Fatalf("expected hop env diagnostic, got %q", stderr.String())
	}
}

func TestShimReportsLaunchFailure(t *testing.T) {
	dir := t.TempDir()
	selfPath := filepath.Join(dir, "LyricIsland.Center.exe")
	targetPath := filepath.Join(dir, nativeCenterExeName)
	if err := os.WriteFile(selfPath, []byte("shim"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(targetPath, []byte("native"), 0o644); err != nil {
		t.Fatal(err)
	}

	var stderr bytes.Buffer
	opts := defaultShimOptions()
	opts.executablePath = func() (string, error) { return selfPath, nil }
	opts.getenv = func(string) string { return "" }
	opts.launch = func(string, []string, string, []string) error {
		return errors.New("access denied")
	}

	code := runShim(nil, &stderr, opts)
	if code != exitCodeLaunchFailed {
		t.Fatalf("expected exit code %d, got %d", exitCodeLaunchFailed, code)
	}
	if !strings.Contains(stderr.String(), "access denied") {
		t.Fatalf("expected launch error in stderr, got %q", stderr.String())
	}
}

func TestRunAppDispatchesLyricsWorker(t *testing.T) {
	calledWorker := false
	calledShim := false
	opts := defaultShimOptions()
	opts.launch = func(string, []string, string, []string) error {
		calledShim = true
		return nil
	}

	var stderr bytes.Buffer
	code := runApp(
		[]string{"--lyrics-worker"},
		strings.NewReader(""),
		io.Discard,
		&stderr,
		func(io.Reader, io.Writer) error {
			calledWorker = true
			return nil
		},
		opts,
	)
	if code != 0 {
		t.Fatalf("expected exit code 0, got %d", code)
	}
	if !calledWorker {
		t.Fatal("expected lyrics worker to be invoked")
	}
	if calledShim {
		t.Fatal("shim must not be invoked when --lyrics-worker is passed")
	}

	codeErr := runApp(
		[]string{"--lyrics-worker"},
		strings.NewReader(""),
		io.Discard,
		&stderr,
		func(io.Reader, io.Writer) error {
			return errors.New("broken pipe")
		},
		opts,
	)
	if codeErr != 1 {
		t.Fatalf("expected exit code 1 on worker error, got %d", codeErr)
	}
}
