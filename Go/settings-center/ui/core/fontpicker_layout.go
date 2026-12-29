package core

import "strings"

// FontPickerLayout 描述字体选择器弹窗及内部核心区域的自适应几何尺寸，
// 确保在 800x600 或 1280x672 视口下完整可见，且搜索框与列表区之间留有明确间距无重叠。
type FontPickerLayout struct {
	PanelX      float32
	PanelY      float32
	PanelW      float32
	PanelH      float32
	SearchX     float32
	SearchY     float32
	SearchW     float32
	SearchH     float32
	ListX       float32
	ListY       float32
	ListW       float32
	ListH       float32
	PreviewX    float32
	PreviewW    float32
	ActionsTopY float32
	RowHeight   float32
	RowPitch    float32
}

// ComputeFontPickerLayout 根据当前窗口宽高计算字体选择器弹窗与内部区域坐标。
func ComputeFontPickerLayout(viewW, viewH float32) FontPickerLayout {
	const (
		marginX   float32 = 24
		marginY   float32 = 24
		idealW    float32 = 780
		idealH    float32 = 588
		pad       float32 = 28
		colGap    float32 = 24
		searchTop float32 = 84
		searchH   float32 = 46
		searchGap float32 = 10
		footerH   float32 = 76
		rowH      float32 = 30
		rowPitch  float32 = 34
	)
	pw := min(idealW, max(float32(520), viewW-marginX*2))
	if viewW > 0 && pw > viewW-16 {
		pw = max(float32(320), viewW-16)
	}
	ph := min(idealH, max(float32(420), viewH-marginY*2))
	if viewH > 0 && ph > viewH-16 {
		ph = max(float32(320), viewH-16)
	}
	px := max(float32(8), (viewW-pw)/2)
	py := max(float32(8), (viewH-ph)/2)

	innerW := max(float32(280), pw-pad*2)
	listW := min(float32(420), innerW*0.58)
	if innerW-listW-colGap < 180 {
		listW = max(float32(180), innerW-colGap-180)
	}
	previewX := px + pad + listW + colGap
	previewW := max(float32(160), pw-pad*2-listW-colGap)

	searchY := py + searchTop
	listY := searchY + searchH + searchGap
	actionsTopY := py + ph - 62
	listH := max(float32(120), (py+ph-footerH)-listY)

	return FontPickerLayout{
		PanelX:      px,
		PanelY:      py,
		PanelW:      pw,
		PanelH:      ph,
		SearchX:     px + pad,
		SearchY:     searchY,
		SearchW:     listW,
		SearchH:     searchH,
		ListX:       px + pad,
		ListY:       listY,
		ListW:       listW,
		ListH:       listH,
		PreviewX:    previewX,
		PreviewW:    previewW,
		ActionsTopY: actionsTopY,
		RowHeight:   rowH,
		RowPitch:    rowPitch,
	}
}

// FilterFontFamilies 按内置字体优先、系统字体去重并按查询关键字不区分大小写过滤，
// 永不施加硬截断上限，保证全部本机字体均可滚动访问。
func FilterFontFamilies(builtin, system []string, defaultFamily, query string) []string {
	q := strings.ToLower(strings.TrimSpace(query))
	seen := make(map[string]struct{}, len(builtin)+len(system))
	out := make([]string, 0, len(builtin)+len(system))
	match := func(name string) bool {
		if name == "" {
			return false
		}
		if q == "" {
			return true
		}
		return strings.Contains(strings.ToLower(name), q)
	}
	for _, family := range builtin {
		if _, dup := seen[family]; dup {
			continue
		}
		seen[family] = struct{}{}
		if match(family) {
			out = append(out, family)
		}
	}
	for _, family := range system {
		if family == "" || family == defaultFamily || family == "Noto Sans SC" {
			continue
		}
		if _, dup := seen[family]; dup {
			continue
		}
		seen[family] = struct{}{}
		if match(family) {
			out = append(out, family)
		}
	}
	return out
}
