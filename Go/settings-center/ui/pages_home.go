// Equal-sized overview cards travel on a continuous ring. Only transforms
// change while the fixed content is laid out at the same size.
package ui

import (
	"math"
	"time"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// Ring geometry (card_ring.rs).
const (
	deckCount = 5
	deckStep  = 360.0
	deckGap   = 24.0
	deckCycle = deckStep * deckCount
)

func ringCount(counts []int) int {
	if len(counts) > 0 && counts[0] > 0 {
		return counts[0]
	}
	return deckCount
}

func deckPhase(position float64, counts ...int) float64 {
	cycle := deckStep * float64(ringCount(counts))
	p := math.Mod(position, cycle)
	if p < 0 {
		p += cycle
	}
	return p / deckStep
}

func deckSlotIndex(slot int, counts ...int) int {
	count := ringCount(counts)
	m := slot % count
	if m < 0 {
		m += count
	}
	return m
}

// deckSnap mirrors ring::snap; deckNearest mirrors ring::nearest.
func deckSnap(position float64) float64 { return math.Round(position/deckStep) * deckStep }

func deckNearest(position float64, card int, counts ...int) float64 {
	count := ringCount(counts)
	cycle := float64(count) * deckStep
	base := float64(card%count) * deckStep
	return base + math.Round((position-base)/cycle)*cycle
}

// deckCardHeight mirrors center_layout::deck_card_height.
func deckCardHeight(viewport float64) float64 {
	h := viewport - 369
	if h < 280 {
		h = 280
	}
	if h > 430 {
		h = 430
	}
	return h
}

var (
	deckSpring     appSpring
	deckSpringInit bool
)

// homePage gives every page the same shell and content bounds, including empty pages.
func (a *App) homePage(x, y, w, viewportH float32) {
	c := ui.Current()
	pages := a.scrollPages()
	count := len(pages)
	cardW := min(w, 980)
	x += (w - cardW) / 2
	h := float32(deckCardHeight(clipH + float64(ContentTop) + 24))

	ui.Box().Key("deck-motion").Style(s.Width(0), s.Height(0)).IgnoreInput(true)
	if !deckSpringInit {
		deckSpring = appSpring{value: deckPos, target: deckPos, at: c.Now()}
		deckSpringInit = true
	}
	spring := &deckSpring
	if deckDragging {
		deckSpringIdle = true
		spring.jump(deckPos, c.Now())
	} else {
		if deckSpringIdle {
			deckTarget = deckPos
			spring.jump(deckPos, c.Now())
		}
		if c.Now().Sub(deckLastInput) >= 160*time.Millisecond && deckTarget != deckSnap(deckTarget) {
			a.deckTo(deckSnap(deckTarget), false)
		}
		if deckTarget != deckSnap(deckTarget) {
			c.After(160*time.Millisecond, a.requestRebuild)
		}
		reduced := a.reducedMotion()
		if deckVel != 0 {
			spring.velocity, deckVel = deckVel, 0
		}
		deckPos = float64(spring.sample(c.Now(), deckTarget, 380, .82, reduced))
		if spring.settled() {
			deckPos = deckTarget
			deckSpringIdle = true
		} else if !deckDragging {
			a.requestAnimFrame()
		}
	}
	// Four persistent slots recycle offscreen. Their layer state must survive
	// a ring seam instead of leaving new native textures for the next GC.
	progress := deckPos / deckStep
	base := int(math.Floor(progress))
	y = max(float32(24), (viewportH-h)/2)
	// Only these four slots can have nonzero visibility. No per-frame slice.
	order := [4]int{base - 1, base, base + 1, base + 2}
	for i := 1; i < len(order); i++ {
		for j := i; j > 0 && math.Abs(float64(order[j])-progress) > math.Abs(float64(order[j-1])-progress); j-- {
			order[j], order[j-1] = order[j-1], order[j]
		}
	}

	// The parent already clips the deck. Do not rasterize a second,
	// full-viewport gradient mask on every card translation.
	for _, slot := range order {
		if count == 1 && slot != base {
			continue
		}
		i := deckSlotIndex(slot, count)
		d := float64(slot) - progress
		dy, _ := deckGeometry(d, h)
		ty := y + float32(dy)
		hidden := ty+h < 0 || ty > viewportH
		card := ui.ButtonBase().Role(ui.RoleGroup).Key("deck-page-"+pages[i]).Label("浏览"+overviewName(pages[i])+"卡片").Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(cardW), s.Height(h), s.X(0), s.Y(float32(dy))).Hidden(hidden)
		wasDragged := a.deckGesture(card, count, h)
		targetSlot := slot
		dist := d
		card.OnKey(func(ev ui.KeyEvent) bool {
			if count < 2 {
				return false
			}
			switch ev.Key {
			case ui.KeyUp, ui.KeyLeft:
				a.deckTo(deckSnap(deckTarget)-deckStep, false)
				a.requestAnimFrame()
				return true
			case ui.KeyDown, ui.KeyRight:
				a.deckTo(deckSnap(deckTarget)+deckStep, false)
				a.requestAnimFrame()
				return true
			}
			return false
		})
		card.OnClick(func() {
			if !wasDragged() && math.Abs(dist) >= .5 {
				a.deckTo(float64(targetSlot)*deckStep, false)
				a.requestAnimFrame()
			}
		})
		if !hidden {
			card.Children(func() { a.deckCard(pages[i], cardW, h, d) })
		}
	}
	if count > 1 {
		btnX := x + cardW - 76
		btnY := max(float32(12), y-40)
		IconButton(&a.Palette, "上一张卡片", btnX, btnY, 32, 32, "chevron_up", true, true, func() {
			a.deckTo(deckSnap(deckTarget)-deckStep, false)
			a.requestAnimFrame()
		})
		IconButton(&a.Palette, "下一张卡片", btnX+40, btnY, 32, 32, "chevron_down", true, true, func() {
			a.deckTo(deckSnap(deckTarget)+deckStep, false)
			a.requestAnimFrame()
		})
	}
}

// Full-sized neighbours keep a constant gap at every intermediate phase.
func deckGeometry(d float64, h float32) (float64, float32) {
	return d * (float64(h) + deckGap), h
}

var (
	deckDragging     bool
	deckMoved        bool
	deckDragLastY    float32
	deckDragLastTime float64
	deckDragVy       float32
)

// The deck ancestor and card backgrounds accept drags; nested buttons retain
// their own presses. Release projects a short fling and never selects a card.
func (a *App) deckGesture(handle ui.Element, count int, h float32) func() bool {
	c := ui.Current()
	if count < 2 {
		return func() bool { return false }
	}
	factor := deckStep / (float64(h) + deckGap)
	handle.OnPointer(func(ev ui.PointerEvent) {
		switch ev.Kind {
		case ui.PointerPress:
			if ev.Button != 0 {
				return
			}
			deckDragging = true
			deckMoved = false
			deckDragLastY = ev.Window.Y
			deckDragLastTime = ev.Time
			deckDragVy = 0
			deckLastInput = c.Now()
		case ui.PointerMove:
			if !deckDragging {
				return
			}
			dy := ev.Window.Y - deckDragLastY
			if dy != 0 {
				deckMoved = true
			}
			if ev.Time > deckDragLastTime {
				if dt := (ev.Time - deckDragLastTime) / 1000.0; dt > 0 {
					deckDragVy = dy / float32(dt)
				}
			}
			deckDragLastY = ev.Window.Y
			deckDragLastTime = ev.Time
			deckLastInput = c.Now()
			if dy != 0 {
				next := deckPos - float64(dy)*factor
				deckPos, deckTarget, deckVel, deckSpringIdle = next, next, 0, true
			}
		case ui.PointerRelease:
			if !deckDragging {
				return
			}
			deckDragging = false
			if deckMoved {
				projection := clampF64(-float64(deckDragVy)*factor*.12, -deckStep, deckStep)
				a.deckTo(deckSnap(deckPos+projection), false)
				deckVel = clampF64(-float64(deckDragVy)*factor, -10000, 10000)
				a.requestAnimFrame()
			}
		case ui.PointerCancel:
			if !deckDragging {
				return
			}
			deckDragging = false
			a.deckTo(deckSnap(deckPos), false)
			a.requestAnimFrame()
		}
	})
	return func() bool { return deckDragging || deckMoved }
}

func (a *App) deckScroll(ev ui.ScrollEvent, h float32) bool {
	if len(a.scrollPages()) < 2 || ev.DY == 0 {
		return true
	}
	if !a.frameNow.IsZero() {
		deckLastInput = a.frameNow
	} else {
		deckLastInput = time.Now()
	}
	if ev.Precise {
		a.deckTo(deckPos+float64(ev.DY)*deckStep/(float64(h)+deckGap), true)
	} else {
		direction := math.Copysign(deckStep, float64(ev.DY))
		from := deckTarget
		if (deckTarget-deckPos)*direction < 0 {
			from = deckPos
		}
		center := deckSnap(deckPos)
		a.deckTo(clampF64(deckSnap(from)+direction, center-2*deckStep, center+2*deckStep), false)
	}
	a.requestAnimFrame()
	return true
}

// StepOverview moves to an adjacent page, shared by controls and preview audits.
func (a *App) StepOverview(direction int) {
	if len(a.scrollPages()) > 1 {
		a.deckTo(deckSnap(deckTarget)+float64(direction)*deckStep, false)
	}
}

// PreviewOverviewProgress drives an isolated diagnostic through real, changing
// card geometry even when Windows has disabled automatic animations.
func (a *App) PreviewOverviewProgress(progress float64, now time.Time) {
	a.deckTo(progress*deckStep, true)
	deckLastInput = now
}

// clampF64 clamps v into [lo, hi].
func clampF64(v, lo, hi float64) float64 {
	if v < lo {
		return lo
	}
	if v > hi {
		return hi
	}
	return v
}

// deckTo moves the ring, snapping immediately when immediate is set.
func (a *App) deckTo(target float64, immediate bool) {
	deckDragging = false
	deckLastInput = time.Now()
	if !a.frameNow.IsZero() {
		deckLastInput = a.frameNow
	}
	deckTarget = target
	if immediate {
		deckPos = target
		deckVel = 0
		deckSpringIdle = true
	} else {
		deckSpringIdle = false
	}
	a.requestRebuild()
}

// The same complete card surface moves through the viewport; only the closest
// page owns controls. Neighbour content remains visible without duplicate titles.
func (a *App) deckCard(key string, w, h float32, d float64) {
	a.overviewCardSurface(overviewRect{key, 0, 0, w, h})
	ui.Box().Key("deck-body").Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(w), s.Height(h), s.ClipInset(s.Inset{Top: 0, Right: 12, Bottom: 12, Left: 12, Radius: 0})).
		IgnoreInput(math.Abs(d) >= .5).AccessHidden(math.Abs(d) >= .5).Children(func() {
		ui.Box().Key("deck-content").Style(s.Width(w), s.Height(h)).Children(func() {
			a.renderOverviewCardBody(overviewRect{key, 0, 0, w, h})
		})
	})
}
