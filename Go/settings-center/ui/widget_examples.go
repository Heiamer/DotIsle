package ui

import (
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

	add("note", map[string]any{"title": "灵感备忘", "text": "把今天过得从容一点\n读完两章书，傍晚出去散步\n给周末的旅行整理清单"}, nil)
	add("anniversary", map[string]any{"title": "下一次海边旅行", "date": now.AddDate(0, 0, 28).Format("2006-01-02")}, nil)
	add("countdown", map[string]any{"title": "新品发布节点", "date": now.AddDate(0, 0, 14).Format("2006-01-02")}, nil)
	add("schedule", map[string]any{"title": "产品设计评审", "deadline": now.AddDate(0, 0, 3).Format("2006-01-02") + " 14:30"}, nil)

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
		"city": "杭州", "temperature": float64(22), "code": float64(0),
		"high": float64(25), "low": float64(16),
		"sunrise": "06:48", "sunset": "17:32", "day": float64(1),
		"feelsLike": float64(21), "humidity": float64(48),
		"forecast": forecast,
	}
	add("weather", map[string]any{"city": "杭州"}, weatherSample)
	add("weatherForecast", map[string]any{"city": "杭州"}, weatherSample)
	add("daylight", map[string]any{"city": "杭州"}, weatherSample)
	add("storage", map[string]any{"drive": "C:"}, map[string]any{"free": float64(256e9), "total": float64(512e9)})
	add("worldClock", map[string]any{"city": "北京"}, map[string]any{
		"city": "北京 · 中国", "clock": now.Format("15:04"),
		"clocks": []any{
			map[string]any{"city": "北京", "clock": now.Format("15:04")},
			map[string]any{"city": "东京", "clock": now.In(time.FixedZone("JST", 9*60*60)).Format("15:04")},
			map[string]any{"city": "纽约", "clock": now.In(time.FixedZone("EST", -5*60*60)).Format("15:04")},
			map[string]any{"city": "伦敦", "clock": now.UTC().Format("15:04")},
		},
	})
	add("launcher", map[string]any{"title": "快捷启动", "target": `C:\Windows\explorer.exe`}, nil)
	add("dropzone", map[string]any{"title": "文件暂存台", "folder": `C:\Users\Desktop\暂存`}, nil)
	add("appFolder", map[string]any{"title": "常用工具", "items": []any{"浏览器.lnk", "终端.lnk", "音乐.lnk", "笔记.lnk"}}, nil)
	add("quote", map[string]any{"title": "每日一言", "text": "少即是多，给桌面留出呼吸的秩序。"}, nil)
	add("habitTracker", map[string]any{"title": "每日阅读", "day": day, "count": float64(1), "goal": float64(1)}, nil)
	add("focus", map[string]any{"title": "专注计时", "minutes": float64(25)}, nil)
	add("pomodoro", map[string]any{"title": "极简番茄钟", "minutes": float64(25)}, nil)
	add("hydration", map[string]any{"title": "饮水打卡", "goalMl": float64(2000)}, nil)
	add("waterGoal", map[string]any{"title": "饮水目标", "goalMl": float64(2000)}, nil)

	deviceBatteries := []any{
		map[string]any{"id": "gallery-example-headphones", "name": "AirPods", "kind": "headphones", "connected": true, "batteryPercent": float64(92)},
		map[string]any{"id": "gallery-example-mouse", "name": "无线鼠标", "kind": "mouse", "connected": true, "batteryPercent": float64(84)},
		map[string]any{"id": "gallery-example-keyboard", "name": "无线键盘", "kind": "keyboard", "connected": true, "batteryPercent": float64(96)},
		map[string]any{"id": "gallery-example-laptop", "name": "本机", "kind": "laptop", "connected": true, "batteryPercent": float64(86)},
	}

	return map[string]any{
		"today":     day,
		"now":       now.Format("15:04"),
		"title":     "慢慢展开",
		"artist":    "清晨电台 · 轻音乐精选",
		"isPlaying": true,
		"weather":   weatherSample,
		"media": map[string]any{
			"title":    "慢慢展开",
			"artist":   "清晨电台",
			"playing":  true,
			"position": float64(94),
			"duration": float64(236),
		},
		"todos": []any{
			map[string]any{"id": "gallery-example-read", "title": "整理产品视觉走查清单", "date": day, "time": "15:00", "completed": false, "daily": false, "color": "#57BFFF"},
			map[string]any{"id": "gallery-example-walk", "title": "傍晚去公园慢跑 30 分钟", "date": day, "time": "18:30", "completed": false, "daily": false, "color": "#9A8BEB"},
			map[string]any{"id": "gallery-example-plan", "title": "阅读设计美学第 4 章", "date": day, "time": "21:00", "completed": false, "daily": false, "color": "#EAB36A"},
		},
		"timers": []any{map[string]any{
			"id": "gallery-example-focus", "name": "深度专注", "mode": "pomodoro",
			"clock": "18:42", "progress": float64(0.28), "subtitle": "第 2 轮 · 25 分钟目标",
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
			"status": "多源实时同步正常",
			"readings": []any{
				map[string]any{
					"provider": "gemini",
					"name":     "Gemini Pro",
					"metrics": []any{
						map[string]any{"label": "日额度", "value": "84%", "percent": float64(84)},
					},
				},
				map[string]any{
					"provider": "openai",
					"name":     "Codex",
					"metrics": []any{
						map[string]any{"label": "周期余量", "value": "72%", "percent": float64(72)},
					},
				},
			},
		},
		"desktopWidgets": widgets,
		"widgetData":     data,
	}
}
