// LyricIsland.Center.exe is the headless online lyrics worker (--lyrics-worker)
// and lightweight forwarding shim for DotIsle.Center.Native.exe.
package main

import (
	"io"
	"os"
)

func runApp(args []string, stdin io.Reader, stdout, stderr io.Writer, worker func(io.Reader, io.Writer) error, opts shimOptions) int {
	if len(args) == 1 && args[0] == "--lyrics-worker" {
		if worker(stdin, stdout) != nil {
			return 1
		}
		return 0
	}
	return runShim(args, stderr, opts)
}

func main() {
	os.Exit(runApp(os.Args[1:], os.Stdin, os.Stdout, os.Stderr, serveLyricsWorker, defaultShimOptions()))
}
