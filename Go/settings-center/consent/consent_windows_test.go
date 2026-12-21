//go:build windows

package consent

import (
	"encoding/json"
	"math"
	"os"
	"path/filepath"
	"testing"
	"time"
	"unsafe"

	"golang.org/x/sys/windows"
)

func relativeLuminance(rgb uint32) float64 {
	chanLum := func(v uint32) float64 {
		s := float64(v&0xFF) / 255.0
		if s <= 0.03928 {
			return s / 12.92
		}
		return math.Pow((s+0.055)/1.055, 2.4)
	}
	return 0.2126*chanLum(rgb>>16) + 0.7152*chanLum(rgb>>8) + 0.0722*chanLum(rgb)
}

func contrastRatio(a, b uint32) float64 {
	l1 := relativeLuminance(a)
	l2 := relativeLuminance(b)
	if l2 > l1 {
		l1, l2 = l2, l1
	}
	return (l1 + 0.05) / (l2 + 0.05)
}

func TestAcceptanceSurvivesApplicationAndDocumentUpdates(t *testing.T) {
	data := t.TempDir()
	if accepted(data) {
		t.Fatal("missing agreement accepted")
	}
	if err := save(data); err != nil {
		t.Fatal(err)
	}
	if !accepted(data) {
		t.Fatal("explicit saved agreement rejected")
	}
	b, err := os.ReadFile(filepath.Join(data, "consent.json"))
	if err != nil {
		t.Fatal(err)
	}
	var r record
	if err = json.Unmarshal(b, &r); err != nil {
		t.Fatal(err)
	}
	for _, change := range []func(*record){func(r *record) { r.AppVersion = "old-version" }, func(r *record) { r.Revision = "old" }, func(r *record) { r.SHA256 = "old-text" }} {
		old := r
		change(&old)
		b, _ := json.Marshal(old)
		if err := os.WriteFile(filepath.Join(data, "consent.json"), b, 0600); err != nil {
			t.Fatal(err)
		}
		if !accepted(data) {
			t.Fatal("previous explicit agreement was forgotten after an update")
		}
	}
	for _, change := range []func(*record){func(r *record) { r.Accepted = false }, func(r *record) { r.AcceptedAt = 0 }} {
		bad := r
		change(&bad)
		b, _ := json.Marshal(bad)
		if err := os.WriteFile(filepath.Join(data, "consent.json"), b, 0600); err != nil {
			t.Fatal(err)
		}
		if accepted(data) {
			t.Fatal("missing or incomplete agreement accepted")
		}
	}
}

func TestAcceptedWithUTF8BOM(t *testing.T) {
	data := t.TempDir()
	raw := append([]byte{0xEF, 0xBB, 0xBF}, []byte(`{"appVersion":"5.6.3","revision":"2026-11-17.1","sha256":"abc","accepted":true,"acceptedAtUnix":1700000000}`)...)
	if err := os.WriteFile(filepath.Join(data, "consent.json"), raw, 0600); err != nil {
		t.Fatal(err)
	}
	if !accepted(data) {
		t.Fatal("UTF-8 BOM consent.json should be accepted")
	}
}

func TestConsentPaletteWCAGContrast(t *testing.T) {
	cases := []struct {
		name string
		pal  consentPalette
	}{
		{"light", resolveConsentPalette(false, false)},
		{"dark", resolveConsentPalette(true, false)},
		{"high-contrast", resolveConsentPalette(true, true)},
	}
	for _, tc := range cases {
		p := tc.pal
		if ratio := contrastRatio(p.Fg, p.Bg); ratio < 4.5 {
			t.Fatalf("%s: fg/bg contrast %.2f < 4.5", tc.name, ratio)
		}
		if ratio := contrastRatio(p.Fg, p.CardBg); ratio < 4.5 {
			t.Fatalf("%s: fg/cardBg contrast %.2f < 4.5", tc.name, ratio)
		}
		if ratio := contrastRatio(p.Muted, p.Bg); ratio < 4.5 {
			t.Fatalf("%s: muted/bg contrast %.2f < 4.5", tc.name, ratio)
		}
		if ratio := contrastRatio(p.CancelText, p.CancelBg); ratio < 4.5 {
			t.Fatalf("%s: cancelText/cancelBg contrast %.2f < 4.5", tc.name, ratio)
		}
		if ratio := contrastRatio(p.AcceptText, p.AcceptBg); ratio < 4.5 {
			t.Fatalf("%s: acceptText/acceptBg contrast %.2f < 4.5", tc.name, ratio)
		}
		if ratio := contrastRatio(p.AcceptText, p.AcceptHoverBg); ratio < 4.5 {
			t.Fatalf("%s: acceptText/acceptHoverBg contrast %.2f < 4.5", tc.name, ratio)
		}
		if ratio := contrastRatio(p.StatusReady, p.Bg); ratio < 4.5 {
			t.Fatalf("%s: statusReady/bg contrast %.2f < 4.5", tc.name, ratio)
		}
	}
}

func TestConsentLayoutDPIAndExpandSemantics(t *testing.T) {
	for _, dpi := range []float64{1.0, 1.5, 2.0} {
		w := scalePx(600, dpi)
		h := scalePx(436, dpi)
		collapsed := computeConsentLayout(w, h, dpi, false)
		expanded := computeConsentLayout(w, h, dpi, true)

		if collapsed.Card.Top <= collapsed.Title.Bottom {
			t.Fatalf("dpi=%.1f: card overlaps header", dpi)
		}
		if collapsed.Prompt.Top <= collapsed.Card.Bottom {
			t.Fatalf("dpi=%.1f: prompt overlaps card", dpi)
		}
		if collapsed.AgreeBtn.Top <= collapsed.Prompt.Bottom {
			t.Fatalf("dpi=%.1f: buttons overlap prompt", dpi)
		}
		if collapsed.DeclineBtn.Right >= collapsed.AgreeBtn.Left {
			t.Fatalf("dpi=%.1f: decline button overlaps agree button", dpi)
		}
		if collapsed.ExpandBtn.Right >= collapsed.DeclineBtn.Left {
			t.Fatalf("dpi=%.1f: expand button overlaps decline button", dpi)
		}
		if expanded.Viewport.width() >= collapsed.Viewport.width() {
			t.Fatalf("dpi=%.1f: expanded viewport should reserve scrollbar space", dpi)
		}
	}

	s := &consentDialogState{
		summaryText: "summary",
		fullText:    "full legal terms",
		focused:     consentFocusAgree,
	}
	if s.activeBody() != "summary" {
		t.Fatal("initial body should be summary")
	}
	s.toggleExpanded()
	if !s.expanded || s.activeBody() != "full legal terms" {
		t.Fatal("toggleExpanded should show full terms")
	}
	s.toggleExpanded()
	if s.expanded || s.activeBody() != "summary" {
		t.Fatal("second toggleExpanded should collapse back to summary")
	}
	s.cycleFocus(false)
	if s.focused != consentFocusExpand {
		t.Fatalf("Tab from agree should wrap to expand, got %v", s.focused)
	}
	s.cycleFocus(false)
	if s.focused != consentFocusDecline {
		t.Fatalf("Tab from expand should move to decline, got %v", s.focused)
	}
	s.cycleFocus(true)
	if s.focused != consentFocusExpand {
		t.Fatalf("Shift+Tab from decline should return to expand, got %v", s.focused)
	}
}

func findConsentWindow(timeout time.Duration) uintptr {
	cls, _ := windows.UTF16PtrFromString(consentWindowClassName)
	procFindWindowW := user32Consent.NewProc("FindWindowW")
	deadline := time.Now().Add(timeout)
	for time.Now().Before(deadline) {
		hwnd, _, _ := procFindWindowW.Call(uintptr(unsafe.Pointer(cls)), 0)
		if hwnd != 0 {
			return hwnd
		}
		time.Sleep(15 * time.Millisecond)
	}
	return 0
}

func TestDocumentDialogEscapeAndCloseDeclineWithoutWritingReceipt(t *testing.T) {
	for _, tc := range []struct {
		name string
		msg  uintptr
		wp   uintptr
	}{
		{"escape", wmKeyDown, vkEscape},
		{"wm_close", wmClose, 0},
	} {
		t.Run(tc.name, func(t *testing.T) {
			data := t.TempDir()
			done := make(chan bool, 1)
			go func() {
				done <- Ensure(data)
			}()
			hwnd := findConsentWindow(5 * time.Second)
			if hwnd == 0 {
				t.Fatal("timed out waiting for COUI 17 consent window")
			}
			procPostMessageW.Call(hwnd, tc.msg, tc.wp, 0)
			if <-done {
				t.Fatalf("%s must decline consent", tc.name)
			}
			if _, err := os.Stat(filepath.Join(data, "consent.json")); !os.IsNotExist(err) {
				t.Fatalf("%s must not write consent.json", tc.name)
			}
		})
	}
}
