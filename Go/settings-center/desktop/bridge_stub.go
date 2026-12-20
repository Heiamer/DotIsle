//go:build !windows

package desktop

// HostFlag matches the Windows desktop widget host CLI flag.
const HostFlag = "desktop-widget-host"

// Host is the non-Windows stub for the desktop widget host bridge.
type Host struct {
	data           string
	supervisor     *Supervisor
	OnCommandError func(command, detail string)
}

// New creates a stub Host on non-Windows platforms.
func New(data string) *Host {
	return &Host{
		data:       data,
		supervisor: NewSupervisor(data),
	}
}

func (h *Host) sup() *Supervisor {
	if h.supervisor == nil {
		h.supervisor = NewSupervisor(h.data)
	}
	return h.supervisor
}

// Status returns the current supervisor status.
func (h *Host) Status() HostStatus {
	return h.sup().Status()
}

// Retry resets the supervisor retry state.
func (h *Host) Retry() {
	h.sup().Retry()
}

// Apply is a no-op on non-Windows platforms.
func (h *Host) Apply(map[string]any) error {
	return nil
}

// Stop stops the stub host.
func (h *Host) Stop() {
	h.sup().OnStopped()
}
