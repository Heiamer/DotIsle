package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"math"
	"time"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

func scheduleText(config map[string]any, now time.Time) (string, string, string) {
	raw := stateString(config, "", "deadline")
	at, err := time.ParseInLocation("2006-01-02 15:04", raw, now.Location())
	if err != nil {
		return tr(i18n.KeyUiDailyWidgetsBe31ac4b), tr(i18n.KeyUiDailyWidgets2bb2e9dc), ""
	}
	minutes := int(math.Ceil(at.Sub(now).Minutes()))
	if minutes <= 0 {
		return tr(i18n.KeyUiDailyWidgets07fb0cce), stateString(config, tr(i18n.KeyWidgetDeadlineImportant), "title"), at.Format(tr(i18n.KeyUiDailyWidgets1bbcf9d6))
	}
	text := fmt.Sprintf(tr(i18n.KeyUiDailyWidgetsB76be406), minutes)
	if minutes >= 1440 {
		text = fmt.Sprintf(tr(i18n.KeyUiDailyWidgetsFd08de6c), minutes/1440, minutes%1440/60)
	} else if minutes >= 60 {
		text = fmt.Sprintf(tr(i18n.KeyUiDailyWidgetsEcf65fd7), minutes/60, minutes%60)
	}
	return text, tr(i18n.KeyUiDailyWidgets3587547e) + stateString(config, tr(i18n.KeyWidgetDeadlineImportant), "title"), at.Format(tr(i18n.KeyUiDailyWidgets1bbcf9d6))
}

func (a *App) scheduleCard(config map[string]any, x, y, w, h float32, small bool) {
	c := ui.Current()
	s := &a.Palette.Scheme
	// TODO(mygo 1.0): c.After(d) asked for a frame later; c.After(d, fn) runs fn then (returning a cancel func): change state in fn
	c.After(time.Minute, a.requestRebuild)
	text, detail, date := scheduleText(config, time.Now())
	size := float32(32)
	if small || w < 220 {
		size = 23
	}
	Label(text, x, y+4, size, s.OnSurface, true, w)
	detailY := float32(50)
	if small {
		detailY = 39
	}
	Label(detail, x, y+detailY, 12, s.OnSurfaceVariant, false, w)
	if date != "" {
		Label(date, x, y+detailY+25, 11, s.Primary, false, w)
	}
}

func usageDuration(ms float64) string {
	m := int(math.Max(0, ms) / 60000)
	if m >= 60 {
		return fmt.Sprintf(tr(i18n.KeyUiDailyWidgetsEcf65fd7), m/60, m%60)
	}
	return fmt.Sprintf(tr(i18n.KeyUiDailyWidgets060fd7ed), m)
}

func (a *App) screenTimeCard(x, y, w, h float32, small bool) {
	p, s := &a.Palette, &a.Palette.Scheme
	data, _ := a.State["screenTime"].(map[string]any)
	today, known := stateFloat(data, "todayMs")
	text := tr(i18n.KeyUiDailyWidgets50d95770)
	if known {
		text = usageDuration(today)
		if today > 0 && today < 60000 {
			text = tr(i18n.KeyUiDailyWidgetsEdec687d)
		}
	}
	size := float32(32)
	if small || w < 220 {
		size = 24
	}
	Label(text, x, y+2, size, s.OnSurface, true, w)
	Label(tr(i18n.KeyUiDailyWidgetsC3aeae83), x, y+44, 11, s.OnSurfaceVariant, false, w)
	yesterday := tr(i18n.KeyUiDailyWidgets37c7ee89)
	if v, ok := stateFloat(data, "yesterdayMs"); ok {
		yesterday = tr(i18n.KeyUiDailyWidgetsE4d8c317) + usageDuration(v)
	}
	chartX, chartW := x, w
	split := w >= 380 && h >= 160
	if split {
		chartX, chartW = x+w*.46, w*.54
		pillBg := AlphaCol(0x111827, 0.045)
		if p.Dark {
			pillBg = AlphaCol(0xFFFFFF, 0.065)
		}
		ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y+72), style.Width(w*.42-8), style.Height(28), style.Radius(10), style.Background(pillBg)).IgnoreInput(true)
		Label(yesterday, x+10, y+79, 11, s.OnSurfaceVariant, false, w*.42-24)
		// TODO(mygo 1.0): .Background(AlphaCol(s.Primary, 0.72)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+2), style.Top(y+h-20), style.Width(5), style.Height(5), style.Radius(2.5), style.Background(AlphaCol(s.Primary, 0.72))).IgnoreInput(true)
		Label(tr(i18n.KeyUiDailyWidgets57050712), x+12, y+h-23, 10, s.OnSurfaceVariant, false, w*.45)
	}
	if h < 190 {
		Label(yesterday, x, y+74, 11, s.OnSurfaceVariant, false, w)
	}
	if !small && h >= 135 {
		week, _ := data["week"].([]any)
		peak := float64(60000)
		for _, value := range week {
			if v, ok := value.(float64); ok && v > peak {
				peak = v
			}
		}
		chartH := float32(34)
		if h > 190 || split {
			chartH = 88
			if !split {
				Label(yesterday, x, y+76, 12, s.OnSurfaceVariant, false, w)
			}
		}
		base := y + h - 25
		// 两条极淡水平刻度线提升数据图表参考精度
		for _, frac := range []float32{0.5, 1.0} {
			gy := base - chartH*frac
			// TODO(mygo 1.0): .Top(gy) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(AlphaCol(s.OnSurface, 0.055)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(chartX), style.Top(gy), style.Width(chartW), style.Height(1), style.Background(AlphaCol(s.OnSurface, 0.055))).IgnoreInput(true)
		}
		bw := ((chartW - 36) / 7)
		if bw < 6 {
			bw = 6
		}
		gap := (chartW - bw*7) / 6
		if gap < 3 {
			gap = 3
		}
		trackBg := AlphaCol(0x111827, 0.045)
		if p.Dark {
			trackBg = AlphaCol(0xFFFFFF, 0.055)
		}
		now := time.Now()
		dayNames := []string{tr(i18n.KeyCommonWeekdayShortSun), tr(i18n.KeyCommonWeekdayShortMon), tr(i18n.KeyCommonWeekdayShortTue), tr(i18n.KeyCommonWeekdayShortWed), tr(i18n.KeyCommonWeekdayShortThu), tr(i18n.KeyCommonWeekdayShortFri), tr(i18n.KeyCommonWeekdayShortSat)}
		for i := 0; i < 7; i++ {
			bx := chartX + float32(i)*(bw+gap)
			// 满高圆角背景轨道槽，避免无记录的日子完全隐形
			// TODO(mygo 1.0): .Left(bx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Width(bw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(bx), style.Top(base-chartH), style.Width(bw), style.Height(chartH), style.Radius(4), style.Background(trackBg)).IgnoreInput(true)
			v, ok := float64(0), false
			if i < len(week) {
				v, ok = week[i].(float64)
			}
			barH := float32(4)
			barCol := mix(s.High, s.Primary, 0.16)
			if ok && v > 0 {
				barH += float32(clamp01(v/peak)) * (chartH - 4)
				barCol = mix(s.High, s.Primary, 0.45)
			}
			if i == 6 {
				barCol = s.Primary
			}
			// TODO(mygo 1.0): .Left(bx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Width(bw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(barCol)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(bx), style.Top(base-barH), style.Width(bw), style.Height(barH), style.Radius(4), style.Background(Col(barCol))).IgnoreInput(true)
			if i == 6 {
				// TODO(mygo 1.0): .Left(bx + (bw-4)/2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Top(base - chartH - 8) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Background(Col(s.Primary)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Position(style.Absolute), style.Left(bx+(bw-4)/2), style.Top(base-chartH-8), style.Width(4), style.Height(4), style.Radius(2), style.Background(Col(s.Primary))).IgnoreInput(true)
			}
			wd := now.AddDate(0, 0, i-6).Weekday()
			lbl := dayNames[wd]
			if i == 6 {
				lbl = tr(i18n.KeyUiDailyWidgetsD2130d70)
			}
			CenteredText(lbl, bx-2, base+4, bw+4, 16, 9.5, s.OnSurfaceVariant, i == 6)
		}
		Label(tr(i18n.KeyUiDailyWidgets42cb91db), chartX, y+4, 10, s.OnSurfaceVariant, false, chartW)
	}
}
