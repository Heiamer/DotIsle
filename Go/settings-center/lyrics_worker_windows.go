//go:build windows

package main

import (
	"io"

	"dotisle/settings/lyrics"
)

func serveLyricsWorker(stdin io.Reader, stdout io.Writer) error {
	return lyrics.Serve(stdin, stdout)
}
