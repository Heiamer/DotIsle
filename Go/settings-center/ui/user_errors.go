package ui

import (
	"log"
	"strings"

	"dotisle/settings/diagnostics"
)

// mapUIError translates a raw Go error into a plain Chinese user message while
// keeping the exact technical detail for diagnostic logs and the error drawer.
func mapUIError(action string, err error) diagnostics.UserError {
	return diagnostics.MapUserError(action, err)
}

// mapBackendError translates a raw backend reply message into a plain Chinese
// user message while keeping the original reply string for diagnostics.
func mapBackendError(action, raw string) diagnostics.UserError {
	return diagnostics.MapBackendMessage(action, raw)
}

// logMappedError writes full technical details to the diagnostic log file.
func logMappedError(source string, ue diagnostics.UserError) {
	if ue.Raw == "" && ue.Summary == "" {
		return
	}
	src := strings.TrimSpace(source)
	if src == "" {
		src = "运行错误"
	}
	if ue.Raw != "" && ue.Raw != ue.Summary {
		log.Printf("[ui:%s] %s | raw=%s", src, ue.Summary, ue.Raw)
		return
	}
	log.Printf("[ui:%s] %s", src, ue.Summary)
}

// reportMappedError logs full technical details, records the entry in the error
// drawer (with expandable/copyable raw detail), and surfaces only the plain
// Chinese summary in a toast notification.
func (a *App) reportMappedError(source, action string, err error) string {
	ue := mapUIError(action, err)
	logMappedError(source, ue)
	a.recordErrorDetail(source, ue.Summary, ue.Raw)
	a.pushToast(ue.Summary)
	return ue.Summary
}

// reportBackendError handles a failed backend IPC reply message.
func (a *App) reportBackendError(source, action, rawMessage string) string {
	ue := mapBackendError(action, rawMessage)
	logMappedError(source, ue)
	a.recordErrorDetail(source, ue.Summary, ue.Raw)
	a.pushToast(ue.Summary)
	return ue.Summary
}

// inlineMappedError logs full technical details, records the error in the
// drawer for troubleshooting, and returns the plain Chinese summary for inline
// form/card error banners.
func (a *App) inlineMappedError(source, action string, err error) string {
	ue := mapUIError(action, err)
	logMappedError(source, ue)
	a.recordErrorDetail(source, ue.Summary, ue.Raw)
	return ue.Summary
}

// inlineBackendError handles a backend failure message for inline UI banners.
func (a *App) inlineBackendError(source, action, rawMessage string) string {
	ue := mapBackendError(action, rawMessage)
	logMappedError(source, ue)
	a.recordErrorDetail(source, ue.Summary, ue.Raw)
	return ue.Summary
}
