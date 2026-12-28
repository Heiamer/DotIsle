//go:build !windows

package main

import (
	"fmt"
	"os"
)

func main() {
	fmt.Fprintln(os.Stderr, "pipeprobe 仅支持 Windows 命名管道环境")
	os.Exit(2)
}
