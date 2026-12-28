//go:build windows

package island

import (
	"sync"
	"testing"
)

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

func TestPumpCloseWhileSignalling(t *testing.T) {
	for i := 0; i < 100; i++ {
		ctrl := NewPumpControl(false)
		if ctrl.wakeHandle() == 0 {
			t.Fatal("failed to create wake event")
		}
		var signals sync.WaitGroup
		signals.Go(func() {
			for j := 0; j < 32; j++ {
				ctrl.SetWindowVisible(j%2 == 0)
				ctrl.SetHasSubscribers(j%2 != 0)
				ctrl.Wake()
			}
		})
		ctrl.Close()
		signals.Wait()
		if ctrl.wakeEvent != 0 {
			t.Fatal("closed pump retained its wake event")
		}
		select {
		case _, ok := <-RunWithControl("", ctrl):
			if ok {
				t.Fatal("closed pump produced a snapshot")
			}
		default:
			t.Fatal("closed pump accepted a new worker")
		}
	}
}
