//go:build windows

package island

import "testing"

func TestPumpControlStateTransitionsAndNilSafety(t *testing.T) {
	var nilCtrl *PumpControl
	if ctx := nilCtrl.Context(); !ctx.WindowVisible || ctx.HasSubscribers {
		t.Fatalf("nil PumpControl context = %+v, want WindowVisible=true", ctx)
	}
	nilCtrl.SetWindowVisible(false)
	nilCtrl.SetHasSubscribers(true)
	nilCtrl.Wake()
	nilCtrl.Close()

	ctrl := NewPumpControl(false)
	defer ctrl.Close()
	if ctx := ctrl.Context(); ctx.WindowVisible || ctx.HasSubscribers {
		t.Fatalf("initial PumpControl context = %+v, want all false", ctx)
	}
	ctrl.SetWindowVisible(true)
	if ctx := ctrl.Context(); !ctx.WindowVisible {
		t.Fatalf("expected WindowVisible=true after SetWindowVisible(true)")
	}
	ctrl.SetHasSubscribers(true)
	if ctx := ctrl.Context(); !ctx.HasSubscribers {
		t.Fatalf("expected HasSubscribers=true after SetHasSubscribers(true)")
	}
	ctrl.SetWindowVisible(false)
	ctrl.SetHasSubscribers(false)
	if ctx := ctrl.Context(); ctx.WindowVisible || ctx.HasSubscribers {
		t.Fatalf("expected all false after reset, got %+v", ctx)
	}
	ctrl.Close()
	ctrl.Close() // idempotent
}
