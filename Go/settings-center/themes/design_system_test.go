package themes

import "testing"

func TestDesignSystemScaleInvariants(t *testing.T) {
	spaces := []struct {
		name string
		val  float32
	}{
		{"SpaceXS60", SpaceXS60},
		{"SpaceSM60", SpaceSM60},
		{"SpaceMD60", SpaceMD60},
		{"SpaceLG60", SpaceLG60},
		{"SpaceXL60", SpaceXL60},
	}
	var prev float32
	for _, s := range spaces {
		if int(s.val)%int(Grid60) != 0 {
			t.Errorf("%s=%.1f must be a multiple of Grid60=%.1f", s.name, s.val, Grid60)
		}
		if s.val <= prev {
			t.Errorf("spacing scale must be strictly monotonic: %s=%.1f <= prev=%.1f", s.name, s.val, prev)
		}
		prev = s.val
	}

	if !(ControlHSM60 < ControlHMD60 && ControlHMD60 < ControlHLG60) {
		t.Errorf("control heights must be strictly increasing: SM=%.1f MD=%.1f LG=%.1f", ControlHSM60, ControlHMD60, ControlHLG60)
	}

	styles := []struct {
		name string
		s    TypeStyle60
	}{
		{"TypePageTitle60", TypePageTitle60},
		{"TypeSectionTitle60", TypeSectionTitle60},
		{"TypeBody60", TypeBody60},
		{"TypeBodyStrong60", TypeBodyStrong60},
		{"TypeCaption60", TypeCaption60},
		{"TypeBadge60", TypeBadge60},
	}
	for _, st := range styles {
		if st.s.Size < MinFontSize60 {
			t.Errorf("%s.Size=%.1f < MinFontSize60=%.1f", st.name, st.s.Size, MinFontSize60)
		}
		if st.s.Weight > CJKMaxWeight60 || st.s.Weight < 400 {
			t.Errorf("%s.Weight=%d out of [400, %d]", st.name, st.s.Weight, CJKMaxWeight60)
		}
		if st.s.LineHeight < st.s.Size {
			t.Errorf("%s.LineHeight=%.1f < Size=%.1f", st.name, st.s.LineHeight, st.s.Size)
		}
	}

	normalMotion := MotionTokens60(false)
	if normalMotion.HoverMs <= 0 || normalMotion.PressMs <= 0 || normalMotion.ModalMs <= 0 {
		t.Errorf("expected positive motion durations in normal mode: %+v", normalMotion)
	}
	reducedMotion := MotionTokens60(true)
	if reducedMotion.HoverMs != 0 || reducedMotion.PressMs != 0 || reducedMotion.ModalMs != 0 {
		t.Errorf("expected zero motion durations in reducedMotion mode: %+v", reducedMotion)
	}
}

func TestStatusTone60Contrast(t *testing.T) {
	modes := []struct {
		name    string
		palette Palette60
		minText float64
	}{
		{"Light", Tokens60(false), 4.5},
		{"Dark", Tokens60(true), 4.5},
		{"HighContrastLight", HighContrastTokens60(false), 7.0},
		{"HighContrastDark", HighContrastTokens60(true), 7.0},
	}
	tones := []struct {
		name string
		tone StatusTone60
	}{
		{"Neutral", ToneNeutral},
		{"Accent", ToneAccent},
		{"Success", ToneSuccess},
		{"Warning", ToneWarning},
		{"Critical", ToneCritical},
	}
	for _, m := range modes {
		for _, tn := range tones {
			c := m.palette.StatusTone(tn.tone)
			ratio := contrastRatio(c.Foreground, c.Background)
			if ratio < m.minText {
				t.Errorf("[%s/%s] contrast %.2f:1 < %.1f:1 (fg=#%06X on bg=#%06X)",
					m.name, tn.name, ratio, m.minText, c.Foreground, c.Background)
			}
		}
	}
}
