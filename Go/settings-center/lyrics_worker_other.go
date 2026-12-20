//go:build !windows

package main

import (
	"errors"
	"io"
)

func serveLyricsWorker(_ io.Reader, _ io.Writer) error {
	return errors.New("lyrics worker is only supported on Windows")
}
