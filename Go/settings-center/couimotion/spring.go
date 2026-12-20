// Package couimotion implements the ColorOS 17 (COUI) second-order damped
// harmonic oscillator spring engine and tactile motion controllers.
//
// All types in this package are pure-Go and platform-independent so unit tests
// run identically on Linux and Windows CI. Every controller clamps dt to prevent
// frame-skipping explosions and automatically sleeps once position and velocity
// settle within epsilon (strict idle zero-CPU).
package couimotion

import "math"

const couiPi = math.Pi

// CouiSpringParams defines a ColorOS 17 spring by its perceptual response
// period (seconds) and bounce factor (0 = critically damped, >0 = underdamped,
// <0 = overdamped).
//
// Natural angular frequency: omega = 2*pi / response
// Damping ratio:             zeta  = clamp(1 - bounce, 0.05, 2.0)
type CouiSpringParams struct {
	Response float64
	Bounce   float64
}

// Official ColorOS 17 (COUI) physical motion presets.
var (
	SpringPressCard        = CouiSpringParams{Response: 0.25, Bounce: 0.00}
	SpringReleaseCard      = CouiSpringParams{Response: 0.50, Bounce: 0.60}
	SpringPressCapsule     = CouiSpringParams{Response: 0.30, Bounce: 0.00}
	SpringReleaseCapsule   = CouiSpringParams{Response: 0.50, Bounce: 0.50}
	SpringSwitch           = CouiSpringParams{Response: 0.40, Bounce: 0.30}
	SpringSeekBarDrag      = CouiSpringParams{Response: 0.06, Bounce: 0.00}
	SpringSeekBarSettle    = CouiSpringParams{Response: 0.28, Bounce: 0.18}
	SpringSeekBarThumb     = CouiSpringParams{Response: 0.25, Bounce: 0.35}
	SpringNavPill          = CouiSpringParams{Response: 0.34, Bounce: 0.22}
	SpringOverscrollReturn = CouiSpringParams{Response: 0.50, Bounce: 0.00}
	SpringMenuOpenScale    = CouiSpringParams{Response: 0.40, Bounce: 0.20}
	SpringMenuOpenOpacity  = CouiSpringParams{Response: 0.27, Bounce: 0.00}
	SpringMenuOpenPath     = CouiSpringParams{Response: 0.29, Bounce: 0.13}
	SpringMenuCloseScale   = CouiSpringParams{Response: 0.21, Bounce: 0.00}
	SpringMenuCloseOpacity = CouiSpringParams{Response: 0.23, Bounce: 0.00}
	SpringMenuClosePath    = CouiSpringParams{Response: 0.21, Bounce: 0.00}
	SpringDefault          = CouiSpringParams{Response: 0.35, Bounce: 0.00}
)

// ParamsFromStiffnessDamping converts classic (stiffness, damping) constants
// into equivalent CouiSpringParams (response, bounce).
func ParamsFromStiffnessDamping(stiffness, damping float64) CouiSpringParams {
	if !isFinite(stiffness) || stiffness <= 0 {
		stiffness = 300
	}
	omega := math.Sqrt(stiffness)
	response := (2 * couiPi) / omega
	if response < 0.01 {
		response = 0.01
	}
	zeta := 1.0
	if isFinite(damping) && damping > 0 {
		zeta = damping / (2 * omega)
	}
	zeta = clamp(zeta, 0.05, 2.0)
	return CouiSpringParams{
		Response: response,
		Bounce:   1.0 - zeta,
	}
}

// Stiffness returns the spring stiffness k = omega^2.
func (p CouiSpringParams) Stiffness() float64 {
	r := p.effectiveResponse()
	omega := (2 * couiPi) / r
	return omega * omega
}

// Damping returns the spring damping coefficient c = 2 * zeta * omega.
func (p CouiSpringParams) Damping() float64 {
	r := p.effectiveResponse()
	omega := (2 * couiPi) / r
	zeta := p.effectiveZeta()
	return 2 * zeta * omega
}

func (p CouiSpringParams) effectiveResponse() float64 {
	if !isFinite(p.Response) || p.Response < 0.01 {
		return 0.35
	}
	return p.Response
}

func (p CouiSpringParams) effectiveZeta() float64 {
	b := p.Bounce
	if !isFinite(b) {
		b = 0
	}
	return clamp(1.0-b, 0.05, 2.0)
}

func isFinite(v float64) bool {
	return !math.IsNaN(v) && !math.IsInf(v, 0)
}

func clamp(v, lo, hi float64) float64 {
	if !isFinite(v) {
		return lo
	}
	if v < lo {
		return lo
	}
	if v > hi {
		return hi
	}
	return v
}

// EvalCubicBezier evaluates cubic-bezier(x1, y1, x2, y2) at normalized time t in [0, 1].
func EvalCubicBezier(t, x1, y1, x2, y2 float64) float64 {
	if !isFinite(t) || t <= 0 {
		return 0
	}
	if t >= 1 {
		return 1
	}
	coord := func(u, p1, p2 float64) float64 {
		inv := 1 - u
		return 3*inv*inv*u*p1 + 3*inv*u*u*p2 + u*u*u
	}
	deriv := func(u, p1, p2 float64) float64 {
		inv := 1 - u
		return 3*inv*inv*p1 + 6*inv*u*(p2-p1) + 3*u*u*(1-p2)
	}
	u, lo, hi := t, 0.0, 1.0
	for i := 0; i < 8; i++ {
		x := coord(u, x1, x2)
		err := x - t
		if math.Abs(err) < 1e-5 {
			break
		}
		if err < 0 {
			lo = u
		} else {
			hi = u
		}
		dx := deriv(u, x1, x2)
		if math.Abs(dx) > 1e-5 {
			next := u - err/dx
			if next > lo && next < hi {
				u = next
				continue
			}
		}
		u = 0.5 * (lo + hi)
	}
	return coord(clamp(u, 0, 1), y1, y2)
}

// ComputePressScaleForArea returns an area-proportional press scale in [0.955, 0.985]
// for ColorOS 17 tactile press feedback (smaller capsules compress slightly more than large cards).
func ComputePressScaleForArea(areaPx2 float64) float64 {
	clamped := clamp(areaPx2, 2400, 26000)
	norm := (clamped - 2400) / (26000 - 2400)
	return 0.955 + 0.030*norm
}

// ComputeSwitchThumbWidthScale returns the ColorOS 17 CouiSwitch elastic horizontal
// stretch factor, peaking at 1.30x near p ≈ 0.347 and returning to 1.0x at both ends.
func ComputeSwitchThumbWidthScale(progress float64, movingToOn bool) float64 {
	p := clamp(progress, 0, 1)
	u := p
	if !movingToOn {
		u = 1 - p
	}
	if u <= 0.0005 || u >= 0.9995 {
		return 1.0
	}
	const kA = 1.063
	const kB = 2.0
	const kPeakU = kA / (kA + kB)
	peakVal := math.Pow(kPeakU, kA) * math.Pow(1-kPeakU, kB)
	raw := math.Pow(u, kA) * math.Pow(1-u, kB)
	bell := 0.0
	if peakVal > 1e-6 {
		bell = clamp(raw/peakVal, 0, 1)
	}
	return 1.0 + 0.30*bell
}

// ComputeOverscrollResistance computes the ColorOS 17 rubber-band resistance:
// 0.4 * (1 - |offset| / viewportHeight).
func ComputeOverscrollResistance(absOffset, viewportHeight float64) float64 {
	vh := viewportHeight
	if !isFinite(vh) || vh < 1 {
		vh = 1
	}
	off := math.Abs(absOffset)
	if !isFinite(off) {
		off = 0
	}
	ratio := clamp(off/vh, 0, 0.95)
	return 0.4 * (1.0 - ratio)
}

// CouiSpring is an analytical 2nd-order damped harmonic oscillator preserving
// position and velocity across mid-flight retargeting and parameter changes.
type CouiSpring struct {
	Value      float64
	Target     float64
	Velocity   float64
	Params     CouiSpringParams
	PosEpsilon float64
	VelEpsilon float64
	Active     bool
}

// NewCouiSpring constructs a resting CouiSpring at initial with default epsilons.
func NewCouiSpring(initial float64, params CouiSpringParams) CouiSpring {
	if !isFinite(initial) {
		initial = 0
	}
	return CouiSpring{
		Value:      initial,
		Target:     initial,
		Params:     params,
		PosEpsilon: 0.0005,
		VelEpsilon: 0.002,
	}
}

// NewCouiSpringStiffnessDamping constructs a resting CouiSpring using explicit
// stiffness and damping coefficients.
func NewCouiSpringStiffnessDamping(initial, stiffness, damping float64) CouiSpring {
	return NewCouiSpring(initial, ParamsFromStiffnessDamping(stiffness, damping))
}

func (s *CouiSpring) posEps() float64 {
	if s.PosEpsilon <= 0 {
		return 0.0005
	}
	return s.PosEpsilon
}

func (s *CouiSpring) velEps() float64 {
	if s.VelEpsilon <= 0 {
		return 0.002
	}
	return s.VelEpsilon
}

// Snap immediately places the spring at v with zero velocity and puts it to sleep.
func (s *CouiSpring) Snap(v float64) {
	if !isFinite(v) {
		v = 0
	}
	s.Value = v
	s.Target = v
	s.Velocity = 0
	s.Active = false
}

// SetTarget updates the spring target while preserving current position and velocity.
func (s *CouiSpring) SetTarget(nextTarget float64) {
	if !isFinite(nextTarget) {
		return
	}
	s.Target = nextTarget
	if math.Abs(s.Value-s.Target) <= s.posEps() && math.Abs(s.Velocity) <= s.velEps() {
		s.Value = s.Target
		s.Velocity = 0
		s.Active = false
		return
	}
	s.Active = true
}

// SetTargetWithParams updates both parameters and target seamlessly mid-flight.
func (s *CouiSpring) SetTargetWithParams(nextTarget float64, params CouiSpringParams) {
	s.Params = params
	s.SetTarget(nextTarget)
}

// Step advances the spring analytically by dt seconds (clamped to [0, 0.05]).
// Returns true while still animating, or false once settled and asleep.
func (s *CouiSpring) Step(dt float64) bool {
	if !s.Active {
		return false
	}
	if !isFinite(dt) || dt <= 0 {
		return true
	}
	clampedDt := clamp(dt, 0, 0.05)
	if clampedDt <= 0 {
		return true
	}

	response := s.Params.effectiveResponse()
	omega := (2 * couiPi) / response
	zeta := s.Params.effectiveZeta()

	x0 := s.Value - s.Target
	v0 := s.Velocity
	if !isFinite(x0) || !isFinite(v0) {
		s.Snap(s.Target)
		return false
	}

	var x, v float64
	switch {
	case zeta < 0.999:
		decay := math.Exp(-zeta * omega * clampedDt)
		wd := omega * math.Sqrt(1-zeta*zeta)
		c1 := x0
		c2 := (v0 + zeta*omega*x0) / wd
		cosT, sinT := math.Cos(wd*clampedDt), math.Sin(wd*clampedDt)
		x = decay * (c1*cosT + c2*sinT)
		v = decay * ((-zeta*omega*c1+wd*c2)*cosT + (-zeta*omega*c2-wd*c1)*sinT)
	case zeta > 1.001:
		sq := math.Sqrt(zeta*zeta - 1)
		r1 := -omega * (zeta - sq)
		r2 := -omega * (zeta + sq)
		denom := r1 - r2
		c1 := (v0 - r2*x0) / denom
		c2 := x0 - c1
		e1 := math.Exp(r1 * clampedDt)
		e2 := math.Exp(r2 * clampedDt)
		x = c1*e1 + c2*e2
		v = c1*r1*e1 + c2*r2*e2
	default:
		decay := math.Exp(-omega * clampedDt)
		c1 := x0
		c2 := v0 + omega*x0
		x = decay * (c1 + c2*clampedDt)
		v = decay * (c2 - omega*(c1+c2*clampedDt))
	}

	if !isFinite(x) || !isFinite(v) {
		s.Snap(s.Target)
		return false
	}
	s.Value = s.Target + x
	s.Velocity = v

	if math.Abs(s.Value-s.Target) <= s.posEps() && math.Abs(s.Velocity) <= s.velEps() {
		s.Value = s.Target
		s.Velocity = 0
		s.Active = false
		return false
	}
	return true
}

// CouiPressMotion drives ColorOS 17 tactile press-and-rebound feedback
// (area-proportional scale + subtle overlay highlight, zero Material Ripple).
type CouiPressMotion struct {
	Scale              CouiSpring
	Overlay            CouiSpring
	Pressed            bool
	IsCapsule          bool
	PressedScaleTarget float64
}

// NewCouiPressMotion creates a resting press motion controller at scale 1.0.
func NewCouiPressMotion() CouiPressMotion {
	m := CouiPressMotion{
		Scale:              NewCouiSpring(1.0, SpringReleaseCard),
		Overlay:            NewCouiSpring(0.0, SpringPressCard),
		PressedScaleTarget: 0.97,
	}
	m.Scale.PosEpsilon = 0.0004
	m.Scale.VelEpsilon = 0.002
	m.Overlay.PosEpsilon = 0.002
	m.Overlay.VelEpsilon = 0.01
	return m
}

// SetPressed updates the pointer pressed state.
func (m *CouiPressMotion) SetPressed(isPressed, capsule bool, areaPx2 float64) {
	targetScale := ComputePressScaleForArea(areaPx2)
	if m.Pressed == isPressed && m.IsCapsule == capsule && math.Abs(m.PressedScaleTarget-targetScale) < 1e-4 {
		return
	}
	m.IsCapsule = capsule
	m.PressedScaleTarget = targetScale
	m.Pressed = isPressed
	if isPressed {
		p := SpringPressCard
		if capsule {
			p = SpringPressCapsule
		}
		m.Scale.SetTargetWithParams(m.PressedScaleTarget, p)
		m.Overlay.SetTargetWithParams(1.0, p)
	} else {
		rel := SpringReleaseCard
		if capsule {
			rel = SpringReleaseCapsule
		}
		m.Scale.SetTargetWithParams(1.0, rel)
		m.Overlay.SetTargetWithParams(0.0, CouiSpringParams{Response: 0.25, Bounce: 0.0})
	}
}

// Step advances scale and overlay springs.
func (m *CouiPressMotion) Step(dt float64) bool {
	a := m.Scale.Step(dt)
	b := m.Overlay.Step(dt)
	return a || b
}

// IsActive reports whether either spring is still animating.
func (m *CouiPressMotion) IsActive() bool {
	return m.Scale.Active || m.Overlay.Active
}

// IsAtRest reports whether the press interaction has fully returned to idle.
func (m *CouiPressMotion) IsAtRest() bool {
	return !m.Pressed && !m.Scale.Active && !m.Overlay.Active &&
		math.Abs(m.Scale.Value-1.0) <= 0.001 && m.Overlay.Value <= 0.002
}

// CouiSwitchMotion drives the ColorOS 17 capsule switch thumb spring and its
// mid-travel 1.3x horizontal elastic stretch.
type CouiSwitchMotion struct {
	Progress      CouiSpring
	TargetChecked bool
	MovingToOn    bool
	Initialized   bool
}

// NewCouiSwitchMotion creates a CouiSwitchMotion configured with SpringSwitch.
func NewCouiSwitchMotion() CouiSwitchMotion {
	m := CouiSwitchMotion{
		Progress:   NewCouiSpring(0, SpringSwitch),
		MovingToOn: true,
	}
	m.Progress.PosEpsilon = 0.0005
	m.Progress.VelEpsilon = 0.003
	return m
}

// SyncChecked synchronizes the switch with the committed checked state.
func (m *CouiSwitchMotion) SyncChecked(checked, animate bool) {
	target := 0.0
	if checked {
		target = 1.0
	}
	if !m.Initialized || !animate {
		m.Initialized = true
		m.TargetChecked = checked
		m.MovingToOn = checked
		m.Progress.Snap(target)
		return
	}
	if checked != m.TargetChecked {
		m.TargetChecked = checked
		m.MovingToOn = checked
		m.Progress.SetTargetWithParams(target, SpringSwitch)
	}
}

// Step advances the switch spring.
func (m *CouiSwitchMotion) Step(dt float64) bool {
	return m.Progress.Step(dt)
}

// ThumbWidthScale returns the horizontal stretch factor (1.0 at rest, peaking ~1.30x mid-travel).
func (m *CouiSwitchMotion) ThumbWidthScale() float64 {
	if !m.Progress.Active {
		return 1.0
	}
	return ComputeSwitchThumbWidthScale(m.Progress.Value, m.MovingToOn)
}

// IsActive reports whether the switch spring is still animating.
func (m *CouiSwitchMotion) IsActive() bool {
	return m.Progress.Active
}

// CouiSeekBarMotion drives the thick capsule COUISeekBar with tight drag follow,
// elastic settle on release, and subtle thumb/track expansion feedback.
type CouiSeekBarMotion struct {
	VisualNorm  CouiSpring
	ThumbScale  CouiSpring
	GlowAlpha   CouiSpring
	Dragging    bool
	Initialized bool
}

// NewCouiSeekBarMotion creates a CouiSeekBarMotion controller.
func NewCouiSeekBarMotion() CouiSeekBarMotion {
	m := CouiSeekBarMotion{
		VisualNorm: NewCouiSpring(0, SpringSeekBarSettle),
		ThumbScale: NewCouiSpring(1.0, SpringSeekBarThumb),
		GlowAlpha:  NewCouiSpring(0.0, CouiSpringParams{Response: 0.22, Bounce: 0.0}),
	}
	m.VisualNorm.PosEpsilon = 0.0004
	m.VisualNorm.VelEpsilon = 0.002
	m.ThumbScale.PosEpsilon = 0.001
	m.ThumbScale.VelEpsilon = 0.005
	m.GlowAlpha.PosEpsilon = 0.003
	m.GlowAlpha.VelEpsilon = 0.01
	return m
}

// SyncTarget updates the SeekBar visual target and interaction state.
func (m *CouiSeekBarMotion) SyncTarget(norm float64, isDragging, hoveredOrFocused, animate bool) {
	clamped := clamp(norm, 0, 1)
	m.Dragging = isDragging
	thumbTarget := 1.0
	if isDragging {
		thumbTarget = 1.12
	}
	glowTarget := 0.0
	if isDragging || hoveredOrFocused {
		glowTarget = 1.0
	}
	if !m.Initialized || !animate {
		m.Initialized = true
		m.VisualNorm.Snap(clamped)
		m.ThumbScale.Snap(thumbTarget)
		m.GlowAlpha.Snap(glowTarget)
		return
	}
	if isDragging {
		m.VisualNorm.SetTargetWithParams(clamped, SpringSeekBarDrag)
		m.ThumbScale.SetTargetWithParams(1.12, SpringPressCapsule)
		m.GlowAlpha.SetTargetWithParams(1.0, CouiSpringParams{Response: 0.18, Bounce: 0.0})
	} else {
		m.VisualNorm.SetTargetWithParams(clamped, SpringSeekBarSettle)
		m.ThumbScale.SetTargetWithParams(1.0, SpringSeekBarThumb)
		m.GlowAlpha.SetTargetWithParams(glowTarget, CouiSpringParams{Response: 0.22, Bounce: 0.0})
	}
}

// Step advances all SeekBar springs.
func (m *CouiSeekBarMotion) Step(dt float64) bool {
	a := m.VisualNorm.Step(dt)
	b := m.ThumbScale.Step(dt)
	c := m.GlowAlpha.Step(dt)
	return a || b || c
}

// IsActive reports whether any SeekBar spring is active.
func (m *CouiSeekBarMotion) IsActive() bool {
	return m.VisualNorm.Active || m.ThumbScale.Active || m.GlowAlpha.Active
}

// Rect is a lightweight float64 rectangle for platform-independent nav indicator tracking.
type Rect struct {
	X, Y, W, H float64
}

// CouiNavPillMotion drives the floating sidebar active capsule indicator glide.
type CouiNavPillMotion struct {
	X, Y, W, H  CouiSpring
	Initialized bool
}

// NewCouiNavPillMotion creates a CouiNavPillMotion controller.
func NewCouiNavPillMotion() CouiNavPillMotion {
	mk := func() CouiSpring {
		s := NewCouiSpring(0, SpringNavPill)
		s.PosEpsilon = 0.08
		s.VelEpsilon = 0.4
		return s
	}
	return CouiNavPillMotion{X: mk(), Y: mk(), W: mk(), H: mk()}
}

// SetTargetRect updates the destination rect of the active nav pill.
func (m *CouiNavPillMotion) SetTargetRect(r Rect, animate bool) {
	if !m.Initialized || !animate {
		m.Initialized = true
		m.X.Snap(r.X)
		m.Y.Snap(r.Y)
		m.W.Snap(r.W)
		m.H.Snap(r.H)
		return
	}
	m.X.SetTargetWithParams(r.X, SpringNavPill)
	m.Y.SetTargetWithParams(r.Y, SpringNavPill)
	m.W.SetTargetWithParams(r.W, SpringNavPill)
	m.H.SetTargetWithParams(r.H, SpringNavPill)
}

// Step advances all 4 rect springs.
func (m *CouiNavPillMotion) Step(dt float64) bool {
	ax := m.X.Step(dt)
	ay := m.Y.Step(dt)
	aw := m.W.Step(dt)
	ah := m.H.Step(dt)
	return ax || ay || aw || ah
}

// CurrentRect returns the interpolated capsule rectangle.
func (m *CouiNavPillMotion) CurrentRect() Rect {
	return Rect{X: m.X.Value, Y: m.Y.Value, W: m.W.Value, H: m.H.Value}
}

// IsActive reports whether the indicator is currently gliding.
func (m *CouiNavPillMotion) IsActive() bool {
	return m.X.Active || m.Y.Active || m.W.Active || m.H.Active
}

// CouiPageTransition drives interruptible directional page switch transitions
// (~340ms cubic-bezier(0.20, 0, 0, 1)) with subtle slide, fade-in, and parallax.
type CouiPageTransition struct {
	Active         bool
	Elapsed        float64
	StartOffsetX   float64
	StartOffsetY   float64
	StartOpacity   float64
	CurrentOffsetX float64
	CurrentOffsetY float64
	CurrentOpacity float64
	Direction      int
}

const pageTransitionDurationSec = 0.340

// NewCouiPageTransition creates a settled page transition at opacity 1.0.
func NewCouiPageTransition() CouiPageTransition {
	return CouiPageTransition{
		StartOpacity:   1.0,
		CurrentOpacity: 1.0,
		Direction:      1,
	}
}

// Start begins (or interrupts) a transition from fromPageIndex to toPageIndex.
func (p *CouiPageTransition) Start(fromPageIndex, toPageIndex int) {
	if fromPageIndex == toPageIndex {
		return
	}
	if toPageIndex > fromPageIndex {
		p.Direction = 1
	} else {
		p.Direction = -1
	}
	baseY := float64(p.Direction) * 18.0
	baseX := float64(p.Direction) * 6.0
	if p.Active {
		p.StartOffsetY = clamp(p.CurrentOffsetY*0.35+baseY, -28, 28)
		p.StartOffsetX = clamp(p.CurrentOffsetX*0.35+baseX, -12, 12)
		p.StartOpacity = clamp(math.Min(p.CurrentOpacity, 0.35), 0.15, 0.85)
	} else {
		p.StartOffsetY = baseY
		p.StartOffsetX = baseX
		p.StartOpacity = 0.18
	}
	p.Elapsed = 0
	p.CurrentOffsetX = p.StartOffsetX
	p.CurrentOffsetY = p.StartOffsetY
	p.CurrentOpacity = p.StartOpacity
	p.Active = true
}

// Step advances the transition by dt seconds.
func (p *CouiPageTransition) Step(dt float64) bool {
	if !p.Active {
		return false
	}
	if !isFinite(dt) || dt <= 0 {
		return true
	}
	p.Elapsed += clamp(dt, 0, 0.05)
	t := clamp(p.Elapsed/pageTransitionDurationSec, 0, 1)
	eased := EvalCubicBezier(t, 0.20, 0.0, 0.0, 1.0)
	remain := 1.0 - eased
	p.CurrentOffsetX = p.StartOffsetX * remain
	p.CurrentOffsetY = p.StartOffsetY * remain
	p.CurrentOpacity = p.StartOpacity + (1.0-p.StartOpacity)*eased
	if t >= 1.0 {
		p.Active = false
		p.CurrentOffsetX = 0
		p.CurrentOffsetY = 0
		p.CurrentOpacity = 1.0
		return false
	}
	return true
}

// ParallaxOffsetY returns a subtle card-order vertical parallax offset during transition.
func (p *CouiPageTransition) ParallaxOffsetY(cardOrder int) float64 {
	if !p.Active {
		return 0
	}
	t := clamp(p.Elapsed/pageTransitionDurationSec, 0, 1)
	remain := 1.0 - EvalCubicBezier(t, 0.20, 0.0, 0.0, 1.0)
	if cardOrder < 0 {
		cardOrder = 0
	}
	if cardOrder > 6 {
		cardOrder = 6
	}
	return float64(p.Direction*cardOrder) * 3.5 * remain
}

// CouiOverscroll drives ColorOS 17 rubber-band scroll boundary resistance and
// smooth ~500ms spring rebound.
type CouiOverscroll struct {
	Offset CouiSpring
}

// NewCouiOverscroll creates a resting CouiOverscroll controller.
func NewCouiOverscroll() CouiOverscroll {
	s := NewCouiSpring(0, SpringOverscrollReturn)
	s.PosEpsilon = 0.15
	s.VelEpsilon = 0.8
	return CouiOverscroll{Offset: s}
}

// ApplyOverscrollDelta absorbs boundary scroll delta with rubber-band resistance
// and triggers smooth spring return to 0.
func (o *CouiOverscroll) ApplyOverscrollDelta(residualDelta, viewportHeight float64) {
	if !isFinite(residualDelta) || math.Abs(residualDelta) <= 0.01 {
		return
	}
	vh := viewportHeight
	if !isFinite(vh) || vh < 120 {
		vh = 120
	}
	resist := ComputeOverscrollResistance(o.Offset.Value, vh)
	maxPull := vh * 0.32
	o.Offset.Value = clamp(o.Offset.Value+residualDelta*resist, -maxPull, maxPull)
	o.Offset.SetTargetWithParams(0, SpringOverscrollReturn)
}

// Step advances the rebound spring.
func (o *CouiOverscroll) Step(dt float64) bool {
	return o.Offset.Step(dt)
}

// Reset snaps the overscroll offset back to 0.
func (o *CouiOverscroll) Reset() {
	o.Offset.Snap(0)
}

// CurrentOffset returns the current overscroll displacement in DIPs.
func (o *CouiOverscroll) CurrentOffset() float64 {
	return o.Offset.Value
}

// IsActive reports whether the overscroll spring is active.
func (o *CouiOverscroll) IsActive() bool {
	return o.Offset.Active || math.Abs(o.Offset.Value) > 0.05
}

// CouiMenuMotion drives 3-channel (scale, opacity, offsetY) spring transitions
// for dropdown menus, popovers, and the search capsule.
type CouiMenuMotion struct {
	Scale       CouiSpring
	Opacity     CouiSpring
	OffsetY     CouiSpring
	Visible     bool
	Initialized bool
}

// NewCouiMenuMotion creates a closed CouiMenuMotion controller.
func NewCouiMenuMotion() CouiMenuMotion {
	m := CouiMenuMotion{
		Scale:   NewCouiSpring(0.90, SpringMenuOpenScale),
		Opacity: NewCouiSpring(0.0, SpringMenuOpenOpacity),
		OffsetY: NewCouiSpring(-8.0, SpringMenuOpenPath),
	}
	m.Scale.PosEpsilon = 0.0005
	m.Scale.VelEpsilon = 0.003
	m.Opacity.PosEpsilon = 0.002
	m.Opacity.VelEpsilon = 0.01
	m.OffsetY.PosEpsilon = 0.08
	m.OffsetY.VelEpsilon = 0.4
	return m
}

// SetVisible transitions the menu/popover between hidden and visible states.
func (m *CouiMenuMotion) SetVisible(show, animate bool) {
	if !m.Initialized || !animate {
		m.Initialized = true
		m.Visible = show
		if show {
			m.Scale.Snap(1.0)
			m.Opacity.Snap(1.0)
			m.OffsetY.Snap(0.0)
		} else {
			m.Scale.Snap(0.90)
			m.Opacity.Snap(0.0)
			m.OffsetY.Snap(-8.0)
		}
		return
	}
	if m.Visible == show {
		return
	}
	m.Visible = show
	if show {
		m.Scale.SetTargetWithParams(1.0, SpringMenuOpenScale)
		m.Opacity.SetTargetWithParams(1.0, SpringMenuOpenOpacity)
		m.OffsetY.SetTargetWithParams(0.0, SpringMenuOpenPath)
	} else {
		m.Scale.SetTargetWithParams(0.90, SpringMenuCloseScale)
		m.Opacity.SetTargetWithParams(0.0, SpringMenuCloseOpacity)
		m.OffsetY.SetTargetWithParams(-8.0, SpringMenuClosePath)
	}
}

// Step advances all 3 popup channels.
func (m *CouiMenuMotion) Step(dt float64) bool {
	a := m.Scale.Step(dt)
	b := m.Opacity.Step(dt)
	c := m.OffsetY.Step(dt)
	return a || b || c
}

// IsActive reports whether any popup channel is animating.
func (m *CouiMenuMotion) IsActive() bool {
	return m.Scale.Active || m.Opacity.Active || m.OffsetY.Active
}

// ShouldRender reports whether the popup is visible or still fading out.
func (m *CouiMenuMotion) ShouldRender() bool {
	return m.Visible || m.Opacity.Value > 0.01
}
