package main

import "dotisle/settings/localapi"

// cloneSnapshot returns a deep copy of an island state snapshot so the UI
// thread, island polling worker, and local API WebSocket streamer never alias
// nested maps or slices.
func cloneSnapshot(src map[string]any) map[string]any {
	return localapi.CloneSnapshot(src)
}
