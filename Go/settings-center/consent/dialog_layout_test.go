package consent

import "testing"

func TestDialogLayoutScrollAndHitTest(t *testing.T) {
	layout := NewDialogLayout()
	layout.SetContentHeight(1400)
	if layout.ReachedBottom {
		t.Fatal("tall disclaimer must not be marked reachedBottom before scrolling")
	}
	if layout.CanAccept() {
		t.Fatal("accept must remain disabled before reaching bottom")
	}
	if thumb := layout.ThumbRect(); thumb.Width() <= 0 || thumb.Height() < 34 {
		t.Fatalf("expected valid scrollbar thumb, got %+v", thumb)
	}

	// 滚动到一半仍不可同意
	layout.ScrollTo(layout.MaxScroll * 0.5)
	if layout.CanAccept() {
		t.Fatal("accept must stay disabled halfway through scrolling")
	}

	// 滚动至底部阈值内解锁同意
	layout.ScrollTo(layout.MaxScroll - 4)
	if !layout.CanAccept() {
		t.Fatal("accept should unlock once scrolled within bottom threshold")
	}

	// 滚回顶部后仍保持已阅读状态（与 C++ consent.cpp 一致）
	layout.ScrollTo(0)
	if !layout.CanAccept() {
		t.Fatal("reachedBottom should remain true after scrolling back up")
	}

	// 命中测试覆盖关键按钮与拖拽区
	closeR := layout.CloseRect()
	if got := layout.HitTest((closeR.Left+closeR.Right)/2, (closeR.Top+closeR.Bottom)/2); got != HitClose {
		t.Fatalf("close hit = %v, want HitClose", got)
	}
	declineR := layout.DeclineRect()
	if got := layout.HitTest((declineR.Left+declineR.Right)/2, (declineR.Top+declineR.Bottom)/2); got != HitDecline {
		t.Fatalf("decline hit = %v, want HitDecline", got)
	}
	acceptR := layout.AcceptRect()
	if got := layout.HitTest((acceptR.Left+acceptR.Right)/2, (acceptR.Top+acceptR.Bottom)/2); got != HitAccept {
		t.Fatalf("accept hit = %v, want HitAccept", got)
	}
	if got := layout.HitTest(40, 30); got != HitHeaderDrag {
		t.Fatalf("header hit = %v, want HitHeaderDrag", got)
	}
}

func TestDialogLayoutShortContentAutoUnlocks(t *testing.T) {
	layout := NewDialogLayout()
	layout.SetContentHeight(120)
	if !layout.ReachedBottom || !layout.CanAccept() {
		t.Fatal("short content fitting in viewport should unlock accept immediately")
	}
	if thumb := layout.ThumbRect(); thumb.Width() != 0 {
		t.Fatalf("short content should not show scrollbar thumb: %+v", thumb)
	}
}
