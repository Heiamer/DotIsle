package main

import (
	"bytes"
	"errors"
	"io"
	"strings"
	"testing"
)

func TestRunAppDispatchesLyricsWorker(t *testing.T) {
	calledWorker := false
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
	)
	if code != 0 {
		t.Fatalf("expected exit code 0, got %d", code)
	}
	if !calledWorker {
		t.Fatal("expected lyrics worker to be invoked")
	}

	codeErr := runApp(
		[]string{"--lyrics-worker"},
		strings.NewReader(""),
		io.Discard,
		&stderr,
		func(io.Reader, io.Writer) error {
			return errors.New("broken pipe")
		},
	)
	if codeErr != 1 {
		t.Fatalf("expected exit code 1 on worker error, got %d", codeErr)
	}
}

func TestRunAppNonWorkerReturnsDiagnostic(t *testing.T) {
	var stderr bytes.Buffer
	code := runApp(
		[]string{"--page=overview"},
		strings.NewReader(""),
		io.Discard,
		&stderr,
		func(io.Reader, io.Writer) error {
			t.Fatal("worker must not be invoked without --lyrics-worker")
			return nil
		},
	)
	if code != 1 {
		t.Fatalf("expected exit code 1, got %d", code)
	}
	if !strings.Contains(stderr.String(), "--lyrics-worker") {
		t.Fatalf("expected diagnostic mentioning --lyrics-worker, got %q", stderr.String())
	}
}
