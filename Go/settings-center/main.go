// LyricIsland.Center.exe is the DotIsle settings center and online lyrics worker (--lyrics-worker).
package main

import (
	"fmt"
	"io"
	"os"
)

func runApp(args []string, stdin io.Reader, stdout, stderr io.Writer, worker func(io.Reader, io.Writer) error) int {
	if len(args) == 1 && args[0] == "--lyrics-worker" {
		if worker(stdin, stdout) != nil {
			return 1
		}
		return 0
	}
	if stderr != nil {
		fmt.Fprintln(stderr, "LyricIsland.Center.exe: interactive GUI is not enabled in this build; pass --lyrics-worker for headless lyrics mode")
	}
	return 1
}

func main() {
	os.Exit(runApp(os.Args[1:], os.Stdin, os.Stdout, os.Stderr, serveLyricsWorker))
}
