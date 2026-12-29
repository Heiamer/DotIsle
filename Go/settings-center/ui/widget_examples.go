package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"math"
	"time"
)

// Gallery examples have their own snapshot and never enter the live app state
// or the widgetAdd command. Cache them by day instead of allocating every frame.
func (a *App) widgetGalleryExamples(now time.Time) *App {
	day := now.Format("2006-01-02")
	if a.widgetExamples == nil || stateString(a.widgetExamples.State, "", "today") != day {
		a.widgetExamples = &App{State: widgetExampleState(now)}
	}
	a.widgetExamples.Palette = a.Palette
	a.widgetExamples.setWidgetLibraryValue("_material", a.widgetLibraryMaterial())
	a.widgetExamples.setWidgetLibraryValue("_opacity", fmt.Sprintf("%.2f", a.widgetLibraryOpacity()))
	return a.widgetExamples
}

func widgetExampleState(now time.Time) map[string]any {
	day := now.Format("2006-01-02")
	widgets := []any{}
	data := map[string]any{}
	add := func(kind string, config, readings map[string]any) {
		id := "gallery-example-" + kind
		widgets = append(widgets, map[string]any{"id": id, "kind": kind, "config": config})
		if readings != nil {
			data[id] = readings
		}
	}

	add("note", map[string]any{"title": tr(i18n.KeyUiWidgetExamplesE1342308), "text": tr(i18n.KeyUiWidgetExamplesD32a8e61)}, nil)
	add("anniversary", map[string]any{"title": tr(i18n.KeyUiWidgetExamples482c78f1), "date": now.AddDate(0, 0, 28).Format("2006-01-02")}, nil)
	add("countdown", map[string]any{"title": tr(i18n.KeyUiWidgetExamples7c0abbd1), "date": now.AddDate(0, 0, 14).Format("2006-01-02")}, nil)
	add("schedule", map[string]any{"title": tr(i18n.KeyUiWidgetExamples3399b714), "deadline": now.AddDate(0, 0, 3).Format("2006-01-02") + " 14:30"}, nil)

	forecast := []any{}
	for offset, d := range []struct{ low, high, code int }{{16, 25, 0}, {15, 23, 3}, {13, 19, 61}} {
		hours := []any{}
		for slot, shape := range []float64{0.1, 0, 0.1, 0.5, 0.9, 1, 0.6, 0.3} {
			hours = append(hours, map[string]any{
				"hour":        float64(slot * 3),
				"temperature": math.Round(float64(d.low) + shape*float64(d.high-d.low)),
				"code":        float64(d.code),
			})
		}
		forecast = append(forecast, map[string]any{
			"date": now.AddDate(0, 0, offset).Format("2006-01-02"),
			"low":  float64(d.low), "high": float64(d.high), "code": float64(d.code),
			"hours": hours,
		})
	}
	weatherSample := map[string]any{
		"city": tr(i18n.KeyWidgetCityHangzhou), "temperature": float64(22), "code": float64(0),
		"high": float64(25), "low": float64(16),
		"sunrise": "06:48", "sunset": "17:32", "day": float64(1),
		"feelsLike": float64(21), "humidity": float64(48),
		"forecast": forecast,
	}
	add("weather", map[string]any{"city": tr(i18n.KeyWidgetCityHangzhou)}, weatherSample)
	add("weatherForecast", map[string]any{"city": tr(i18n.KeyWidgetCityHangzhou)}, weatherSample)
	add("daylight", map[string]any{"city": tr(i18n.KeyWidgetCityHangzhou)}, weatherSample)
	add("storage", map[string]any{"drive": "C:"}, map[string]any{"free": float64(256e9), "total": float64(512e9)})
	add("worldClock", map[string]any{"city": tr(i18n.KeyWidgetCityBeijing)}, map[string]any{
		"city": tr(i18n.KeyUiWidgetExamplesD32f5bfd), "clock": now.Format("15:04"),
		"clocks": []any{
			map[string]any{"city": tr(i18n.KeyWidgetCityBeijing), "clock": now.Format("15:04")},
			map[string]any{"city": tr(i18n.KeyWidgetCityTokyo), "clock": now.In(time.FixedZone("JST", 9*60*60)).Format("15:04")},
			map[string]any{"city": tr(i18n.KeyWidgetCityNewYork), "clock": now.In(time.FixedZone("EST", -5*60*60)).Format("15:04")},
			map[string]any{"city": tr(i18n.KeyWidgetCityLondon), "clock": now.UTC().Format("15:04")},
		},
	})
	add("launcher", map[string]any{"title": tr(i18n.KeyWidgetLauncherTitle), "target": `C:\Windows\explorer.exe`}, nil)
	add("dropzone", map[string]any{"title": tr(i18n.KeyWidgetShelfTitle), "folder": tr(i18n.KeyUiWidgetExamples8b68c0fb)}, nil)
	add("appFolder", map[string]any{"title": tr(i18n.KeyUiWidgetExamplesD90c753c), "items": []any{tr(i18n.KeyUiWidgetExamples22c44250), tr(i18n.KeyUiWidgetExamples067fa5a3), tr(i18n.KeyUiWidgetExamplesB724625d), tr(i18n.KeyUiWidgetExamples021ce4eb)}}, nil)
	add("quote", map[string]any{"title": tr(i18n.KeyWidgetQuoteTitle), "text": tr(i18n.KeyUiWidgetExamples554284d9)}, nil)
	add("habitTracker", map[string]any{"title": tr(i18n.KeyUiWidgetExamplesDc381c81), "day": day, "count": float64(1), "goal": float64(1)}, nil)
	add("focus", map[string]any{"title": tr(i18n.KeyWidgetFocusTitle), "minutes": float64(25)}, nil)
	add("pomodoro", map[string]any{"title": tr(i18n.KeyWidgetFocusMinimalPomo), "minutes": float64(25)}, nil)
	add("hydration", map[string]any{"title": tr(i18n.KeyWidgetWaterCheckin), "goalMl": float64(2000)}, nil)
	add("waterGoal", map[string]any{"title": tr(i18n.KeyWidgetWaterGoalTitle), "goalMl": float64(2000)}, nil)

	deviceBatteries := []any{
		map[string]any{"id": "gallery-example-headphones", "name": "AirPods", "kind": "headphones", "connected": true, "batteryPercent": float64(92)},
		map[string]any{"id": "gallery-example-mouse", "name": tr(i18n.KeyUiWidgetExamples0ba37902), "kind": "mouse", "connected": true, "batteryPercent": float64(84)},
		map[string]any{"id": "gallery-example-keyboard", "name": tr(i18n.KeyUiWidgetExamplesC3e2edaf), "kind": "keyboard", "connected": true, "batteryPercent": float64(96)},
		map[string]any{"id": "gallery-example-laptop", "name": tr(i18n.KeyWidgetDevThisPc), "kind": "laptop", "connected": true, "batteryPercent": float64(86)},
	}

	return map[string]any{
		"today":     day,
		"now":       now.Format("15:04"),
		"title":     tr(i18n.KeyUiWidgetExamples598fb8cd),
		"artist":    tr(i18n.KeyUiWidgetExamplesA0fbf4b2),
		"isPlaying": true,
		"weather":   weatherSample,
		"media": map[string]any{
			"title":    tr(i18n.KeyUiWidgetExamples598fb8cd),
			"artist":   tr(i18n.KeyUiWidgetExamplesBb157a76),
			"playing":  true,
			"position": float64(94),
			"duration": float64(236),
		},
		"todos": []any{
			map[string]any{"id": "gallery-example-read", "title": tr(i18n.KeyUiWidgetExamples4b13b520), "date": day, "time": "15:00", "completed": false, "daily": false, "color": "#57BFFF"},
			map[string]any{"id": "gallery-example-walk", "title": tr(i18n.KeyUiWidgetExamples3909cb24), "date": day, "time": "18:30", "completed": false, "daily": false, "color": "#9A8BEB"},
			map[string]any{"id": "gallery-example-plan", "title": tr(i18n.KeyUiWidgetExamples4653af75), "date": day, "time": "21:00", "completed": false, "daily": false, "color": "#EAB36A"},
		},
		"timers": []any{map[string]any{
			"id": "gallery-example-focus", "name": tr(i18n.KeyUiFocusSession606ea76e38), "mode": "pomodoro",
			"clock": "18:42", "progress": float64(0.28), "subtitle": tr(i18n.KeyUiWidgetExamplesCc314b75),
			"focus": float64(1500), "rest": float64(300), "duration": float64(1500),
			"phase": "focus", "elapsedMs": float64(378000), "running": true,
			"finished": false, "round": float64(2), "rounds": float64(4),
		}},
		"systemMetrics": map[string]any{
			"cpuPercent":      float64(23),
			"memoryPercent":   float64(41),
			"gpuPercent":      float64(18),
			"diskPercent":     float64(54),
			"memoryUsedGiB":   float64(13.1),
			"memoryTotalGiB":  float64(32),
			"batteryPercent":  float64(86),
			"externalPower":   true,
			"cpuTemperature":  float64(48),
			"rxKiB":           float64(6420),
			"txKiB":           float64(860),
			"readKiB":         float64(42800),
			"writeKiB":        float64(18500),
			"volume":          float64(68),
			"brightness":      float64(82),
			"muted":           false,
			"wirelessDevices": deviceBatteries,
		},
		"deviceBatteries": deviceBatteries,
		"hydrationToday":  map[string]any{"drankMl": float64(1250)},
		"reminderPlugins": map[string]any{"hydration": map[string]any{"dailyGoalMl": float64(2000)}},
		"focusStats":      map[string]any{"todayMs": float64(95 * 60000)},
		"screenTime": map[string]any{
			"todayMs":     float64(218 * 60000),
			"yesterdayMs": float64(264 * 60000),
			"week":        []any{float64(185 * 60000), float64(242 * 60000), float64(205 * 60000), float64(320 * 60000), float64(228 * 60000), float64(312 * 60000), float64(218 * 60000)},
		},
		"aiQuota": map[string]any{
			"status": tr(i18n.KeyUiWidgetExamplesFbb09745),
			"readings": []any{
				map[string]any{
					"provider": "gemini",
					"name":     "Gemini Pro",
					"metrics": []any{
						map[string]any{"label": tr(i18n.KeyUiWidgetExamplesE4e83652), "value": "84%", "percent": float64(84)},
					},
				},
				map[string]any{
					"provider": "openai",
					"name":     "Codex",
					"metrics": []any{
						map[string]any{"label": tr(i18n.KeyUiWidgetExamples5a6e633b), "value": "72%", "percent": float64(72)},
					},
				},
			},
		},
		"desktopWidgets": widgets,
		"widgetData":     data,
	}
}
