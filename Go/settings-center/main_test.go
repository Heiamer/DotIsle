package main

import (
	"errors"
	"io"
	"strings"
	"testing"
)

func TestTryRunLyricsWorkerDispatchesHeadlessMode(t *testing.T) {
	calledWorker := false
	handled, code := tryRunLyricsWorker(
		[]string{"--lyrics-worker"},
		strings.NewReader(""),
		io.Discard,
		func(io.Reader, io.Writer) error {
			calledWorker = true
			return nil
		},
	)
	if !handled || code != 0 {
		t.Fatalf("expected handled=true code=0, got handled=%v code=%d", handled, code)
	}
	if !calledWorker {
		t.Fatal("expected lyrics worker to be invoked")
	}

	handledErr, codeErr := tryRunLyricsWorker(
		[]string{"--lyrics-worker"},
		strings.NewReader(""),
		io.Discard,
		func(io.Reader, io.Writer) error {
			return errors.New("broken pipe")
		},
	)
	if !handledErr || codeErr != 1 {
		t.Fatalf("expected handled=true code=1 on worker error, got handled=%v code=%d", handledErr, codeErr)
	}
}

func TestTryRunLyricsWorkerAllowsInteractiveGuiLaunch(t *testing.T) {
	handled, code := tryRunLyricsWorker(
		[]string{"--page=overview"},
		strings.NewReader(""),
		io.Discard,
		func(io.Reader, io.Writer) error {
			t.Fatal("worker must not be invoked without --lyrics-worker")
			return nil
		},
	)
	if handled || code != 0 {
		t.Fatalf("expected handled=false code=0 for GUI route, got handled=%v code=%d", handled, code)
	}
}
