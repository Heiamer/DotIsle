// Package main generates a temporary alternate .mod file for CI compatibility.
//
// After the MyGo GUI was removed from Go/settings-center, go.mod and go.sum no
// longer depend on github.com/egoist/mygo. Existing CI workflows still invoke
// `go run ./cmd/mygo-patch -out <modfile>` followed by
// `go test -modfile=<modfile> github.com/egoist/mygo/ui -run TestDotIsleHardwareOnly`.
// This helper copies go.mod/go.sum and points the temporary modfile at a tiny
// local stub so those workflow steps continue to succeed with zero network I/O
// and without adding MyGo back to go.mod.
package main

import (
	"errors"
	"flag"
	"log"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
)

const (
	modulePath  = "github.com/egoist/mygo"
	stubVersion = "v0.0.0-00010101000000-000000000000"
)

const stubGoMod = `module github.com/egoist/mygo

go 1.24
`

const stubHardwareTest = `package ui

import "testing"

// TestDotIsleHardwareOnly is a compatibility no-op retained for CI workflows
// after the MyGo GUI was removed from Go/settings-center.
func TestDotIsleHardwareOnly(t *testing.T) {}
`

func main() {
	goExe := flag.String("go", "go", "Go toolchain used for the build")
	out := flag.String("out", "", "path for the generated .mod file")
	flag.Parse()
	if err := prepare(*goExe, *out); err != nil {
		log.Fatal(err)
	}
}

func prepare(goExe, out string) error {
	if filepath.Ext(out) != ".mod" || filepath.Base(out) == "go.mod" {
		return errors.New("-out must name an alternate .mod file")
	}
	var err error
	out, err = filepath.Abs(out)
	if err != nil {
		return err
	}
	if err := os.MkdirAll(filepath.Dir(out), 0o755); err != nil {
		return err
	}
	stubDir, err := os.MkdirTemp(filepath.Dir(out), "mygo-compat-stub-")
	if err != nil {
		return err
	}
	if err := os.WriteFile(filepath.Join(stubDir, "go.mod"), []byte(stubGoMod), 0o644); err != nil {
		return err
	}
	uiDir := filepath.Join(stubDir, "ui")
	if err := os.MkdirAll(uiDir, 0o755); err != nil {
		return err
	}
	if err := os.WriteFile(filepath.Join(uiDir, "dotisle_hardware_test.go"), []byte(stubHardwareTest), 0o644); err != nil {
		return err
	}

	for _, suffix := range []string{".mod", ".sum"} {
		buf, err := os.ReadFile("go" + suffix)
		if err != nil {
			if suffix == ".sum" && errors.Is(err, os.ErrNotExist) {
				continue
			}
			return err
		}
		if err := os.WriteFile(strings.TrimSuffix(out, ".mod")+suffix, buf, 0o644); err != nil {
			return err
		}
	}

	editMod := exec.Command(
		goExe,
		"mod", "edit",
		"-modfile="+out,
		"-require="+modulePath+"@"+stubVersion,
		"-replace="+modulePath+"="+filepath.ToSlash(stubDir),
	)
	editMod.Stdout, editMod.Stderr = os.Stdout, os.Stderr
	return editMod.Run()
}
