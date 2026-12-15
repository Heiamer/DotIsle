package main

import (
	"fmt"
	"os"
	"strings"

	"dotisle/settings/island"
)

func main() {
	if !strings.HasPrefix(os.Getenv("LYRICISLAND_TEST_PIPE"), "LyricIsland.Settings.test.cpp.") {
		panic("refusing to contact a non-test island")
	}
	for _, command := range []string{"state", "ping", "unsupported", "exit"} {
		reply, err := island.Request(command, nil)
		if err != nil || reply["success"] != (command != "unsupported") {
			panic(fmt.Sprintf("%s: %v %v", command, reply, err))
		}
		if command == "state" {
			if reply["renderer"] != "Direct2D 1.1 POC" || reply["version"] != "5.6.1" || fmt.Sprint(reply["processId"]) != os.Args[1] || !island.SameDataDir(reply["dataDirectory"].(string), os.Args[2]) {
				panic("unexpected state")
			}
		}
		fmt.Printf("Go island.Request(%q): OK\n", command)
	}
}
