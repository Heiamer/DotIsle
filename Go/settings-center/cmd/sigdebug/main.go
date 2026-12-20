//go:build windows

// sigdebug prints wordmark parse statistics to locate the blank-render bug.
package main

import (
	"dotisle/settings/ui"
)

func main() {
	ui.DebugSignature()
}
